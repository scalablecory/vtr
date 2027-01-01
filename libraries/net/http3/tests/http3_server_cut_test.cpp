// http3::server and a handler whose request's body never ends: the server's end, or the read's
// time, ends the handler's read, and what the handler then says, or does not say, is what the
// client hears. What it wrote before is a part: it is never taken for the whole answer.
#include "http3_server_scenario.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

using namespace http3_server_scenario;

namespace {

constexpr std::size_t sent = 100; // of the body, whose end never comes

// Each request reads until its body ends or cannot go on. Then it does what its path says, which
// is nothing for "silent", nor for "early", which has set a status and a trailer before it reads.
// "echo" writes each piece that it reads, and nothing more unless the path says so. /s/ streams
// its answer, which the server's end stops at once; the others have a buffered one, and are
// stopped at the cut.
struct archive {
  struct for_one {
    explicit for_one(archive& all) noexcept : of(&all) {}
    static constexpr bool pulls_body = true;
    bool streams(const http::request_head& head) const noexcept {
      return head.target.starts_with("/s/");
    }
    vtr::task<void> operator()(const http::request& rq, http::response& rs) {
      const std::string path(rq.target());
      if (path == "/early")
        rs.status = 204;
      for (;;) {
        const auto piece = co_await of->next(*rq.streamed_body());
        if (piece.empty())
          break;
        if (path.starts_with("/echo"))
          (void)rs.write(std::string(piece.size(), 'b'));
      }
      if (path == "/204")
        rs.status = 204;
      if (path == "/text" || path == "/echo-text")
        (void)rs.write("cut");
    }
    template <class Body, class Out>
    vtr::task<void> stream(const http::request_head& head, Body& body, Out& out) {
      const std::string path(head.target);
      if (path.starts_with("/s/head"))
        CHECK(co_await out.flush());
      if (path == "/s/early") {
        out.status = 204;
        (void)out.add_trailer("x-state", "whole");
      }
      for (;;) {
        const auto piece = co_await of->next(body);
        if (piece.empty())
          break;
        if (path.starts_with("/s/echo"))
          CHECK(co_await out.write(piece));
      }
      if (path.ends_with("finish"))
        of->finished = co_await out.finish();
      if (path == "/s/204")
        out.status = 204;
      if (path.ends_with("trailer"))
        (void)out.add_trailer("x-state", "cut");
      if (path.ends_with("text")) {
        (void)co_await out.write(std::string_view("cut"));
        CHECK(!co_await body.read()); // which takes nothing back of what was said
      }
    }
    void refusal_response(const http::request_head*, std::string_view reason,
                          http::response& rs) noexcept {
      ++of->refusals;
      (void)rs.write("no: ");
      (void)rs.write(reason);
    }
    archive* of;
  };
  // The next piece; nothing when the body has ended or cannot go on.
  template <class Body>
  vtr::task<std::span<const std::byte>> next(Body& body) {
    const auto piece = co_await body.read();
    if (!piece) {
      why = piece.error();
      co_return std::span<const std::byte>{};
    }
    got += piece->size();
    co_return *piece;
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
  for (const char* const path : {"/silent", "/early", "/s/silent", "/s/early"}) {
    const h3::testing::exchange got = ended(path);
    CHECK_EQ(got.status, 503u);
    CHECK_EQ(got.response_body, "no: the server is stopping");
    CHECK(!got.reset);
  }
}

TEST_CASE("http3 server: who says nothing of a cut body behind its head has its stream reset, "
          "whatever it wrote before") {
  for (const char* const path : {"/s/head", "/s/echo"}) {
    archive handler;
    const h3::testing::exchange got = upload(handler, path, cut_by::the_end);
    CHECK(got.reset);
    CHECK(got.reset_code == std::uint64_t(h3::error_code::internal_error));
    CHECK_EQ(handler.refusals, 0); // asked for no page, which could not go
  }
  // A buffered answer of which a part is written is replaced: nothing of it has gone.
  const h3::testing::exchange got = ended("/echo");
  CHECK_EQ(got.status, 503u);
  CHECK_EQ(got.response_body, "no: the server is stopping");
}

TEST_CASE("http3 server: what is written after the server's end cut the body, or a finish(), "
          "stands") {
  const std::string part(sent, 'b');
  for (const char* const path : {"/echo-text", "/s/echo-text"}) {
    const h3::testing::exchange got = ended(path);
    CHECK_EQ(got.status, 200u);
    CHECK_EQ(got.response_body, part + "cut");
    CHECK(!got.reset);
  }
  for (const char* const path : {"/s/finish", "/s/echo-finish"}) {
    archive handler;
    const h3::testing::exchange got = upload(handler, path, cut_by::the_end);
    CHECK_EQ(got.status, 200u);
    CHECK_EQ(got.response_body, std::string_view(path) == "/s/finish" ? std::string() : part);
    CHECK(!got.reset);
    CHECK(handler.finished == true);
    CHECK_EQ(handler.refusals, 0);
  }
}

TEST_CASE("http3 server: a finish() behind a read that ran out of time is answered 408, once") {
  archive handler;
  const h3::testing::exchange got = upload(handler, "/s/finish", cut_by::the_time);
  CHECK(handler.why == io::error::timed_out);
  CHECK(handler.finished == false);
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
