// http3::server and a handler whose request's body never ends: the server's end, or the read's
// time, ends the handler's read, and what the handler then says, or does not say, is what the
// client hears. An upload that was cut is never answered with a 200 that nobody said.
#include "http3_server_scenario.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

using namespace http3_server_scenario;

namespace {

constexpr std::size_t sent = 100; // of the body, whose end never comes

// Each request reads until its body ends or cannot go on. Then it does what its path says, which
// is nothing for "silent". /s/ streams its answer, which the server's end stops at once; the
// others have a buffered one, and are stopped at the cut.
struct archive {
  struct for_one {
    explicit for_one(archive& all) noexcept : of(&all) {}
    static constexpr bool pulls_body = true;
    bool streams(const http::request_head& head) const noexcept {
      return head.target.starts_with("/s/");
    }
    vtr::task<void> operator()(const http::request& rq, http::response& rs) {
      const std::string path(rq.target());
      co_await of->reads(*rq.streamed_body());
      if (path == "/204")
        rs.status = 204;
      if (path == "/text")
        (void)rs.write("cut");
    }
    template <class Body, class Out>
    vtr::task<void> stream(const http::request_head& head, Body& body, Out& out) {
      const std::string path(head.target);
      if (path.starts_with("/s/head"))
        CHECK(co_await out.flush());
      co_await of->reads(body);
      if (path == "/s/finish")
        of->finished = co_await out.finish();
      if (path == "/s/204")
        out.status = 204;
      if (path.ends_with("trailer"))
        (void)out.add_trailer("x-state", "cut");
      if (path == "/s/text")
        (void)co_await out.write(std::string_view("cut"));
    }
    void refusal_response(const http::request_head*, std::string_view reason,
                          http::response& rs) noexcept {
      ++of->refusals;
      (void)rs.write("no: ");
      (void)rs.write(reason);
    }
    archive* of;
  };
  template <class Body>
  vtr::task<void> reads(Body& body) {
    for (;;) {
      const auto piece = co_await body.read();
      if (!piece)
        why = piece.error();
      if (!piece || piece->empty())
        break;
      got += piece->size();
    }
  }
  std::size_t got = 0;
  std::optional<io::error> why;
  std::optional<bool> finished; // what a finish() said
  int refusals = 0;
};

enum class cut_by : std::uint8_t { the_end, the_time, nothing };

// The answer to an upload to `path` that `by` cuts.
h3::testing::exchange upload(archive& handler, std::string path, cut_by by) {
  h3::server_config cfg;
  cfg.drain_timeout = time::seconds(5);
  cfg.read_timeout = by == cut_by::the_time ? time::milliseconds(200) : time::seconds(60);
  scenario<archive> sc(handler, {.latency = time::milliseconds(5)}, 1, cfg);
  h3::testing::exchange x = get(std::move(path));
  x.method = "POST";
  x.body = std::string(sent, 'b');
  x.open_ended = by != cut_by::nothing;
  sc.app.requests.push_back(x);
  sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
  REQUIRE(sc.fx.run_until([&] { return handler.got == sent; }, time::seconds(5)));
  if (by == cut_by::the_end) {
    sc.stop_server();
    sc.cut.request_cancel();
  }
  REQUIRE(sc.fx.run_until([&] { return sc.app.requests[0].done; }, time::seconds(4)));
  return sc.app.requests[0];
}
h3::testing::exchange ended(std::string path) {
  archive handler;
  const h3::testing::exchange got = upload(handler, std::move(path), cut_by::the_end);
  CHECK(handler.why == io::error::canceled);
  return got;
}

} // namespace

TEST_CASE("http3 server: who says nothing of a body that the server's end cut is answered for, "
          "with 503") {
  for (const char* const path : {"/silent", "/s/silent", "/s/finish"}) {
    const h3::testing::exchange got = ended(path);
    CHECK_EQ(got.status, 503u);
    CHECK_EQ(got.response_body, "no: the server is stopping");
    CHECK(!got.reset);
  }
}

TEST_CASE("http3 server: a finish() that says nothing of a cut body says false, and is answered "
          "for once") {
  archive handler;
  CHECK_EQ(upload(handler, "/s/finish", cut_by::the_end).status, 503u);
  REQUIRE(handler.finished.has_value());
  CHECK(!*handler.finished);
  CHECK_EQ(handler.refusals, 1);
}

TEST_CASE("http3 server: who says nothing of a cut body behind its head has its stream reset") {
  archive handler;
  const h3::testing::exchange got = upload(handler, "/s/head", cut_by::the_end);
  CHECK(got.reset);
  CHECK(got.reset_code == std::uint64_t(h3::error_code::internal_error));
  CHECK_EQ(handler.refusals, 0); // asked for no page, which could not go
}

TEST_CASE("http3 server: a finish() behind a read that ran out of time is answered 408, once") {
  archive handler;
  const h3::testing::exchange got = upload(handler, "/s/finish", cut_by::the_time);
  CHECK(handler.why == io::error::timed_out);
  CHECK_EQ(got.status, 408u);
  CHECK_EQ(got.response_body, "no: request body timeout");
  CHECK_EQ(handler.refusals, 1);
}

TEST_CASE("http3 server: text, a status or a trailer is an answer, also for a body that the "
          "server's end cut") {
  for (const char* const path : {"/204", "/s/204"})
    CHECK_EQ(ended(path).status, 204u);
  for (const char* const path : {"/text", "/s/text"}) {
    const h3::testing::exchange got = ended(path);
    CHECK_EQ(got.status, 200u);
    CHECK_EQ(got.response_body, "cut");
  }
  for (const char* const path : {"/s/trailer", "/s/head-trailer"}) {
    const h3::testing::exchange got = ended(path);
    CHECK_EQ(got.status, 200u);
    CHECK(!got.reset);
    REQUIRE(got.response_trailers.size() == 1u);
    CHECK_EQ(got.response_trailers[0].second, "cut");
  }
}

TEST_CASE("http3 server: who says nothing of a whole body has an empty 200") {
  for (const char* const path : {"/silent", "/s/silent", "/s/finish"}) {
    archive handler;
    CHECK_EQ(upload(handler, path, cut_by::nothing).status, 200u);
    CHECK_EQ(handler.refusals, 0);
  }
}
