// The pulling and mixed handler kinds waiting for their response buffers
// (vtr/http/sources.hpp), and serve_sources' refusal over the connection limit, which never
// waits. Over simulated streams with a virtual clock.
#include "http_sources_fixture.hpp"
#include <vtr/io/testing/failing.hpp>
#include <vtr/testing/testing.hpp>

namespace {
// Reads the whole body, then answers how much there was.
struct pulling_handler_type {
  static constexpr bool pulls_body = true;
  int calls = 0;
  std::uint64_t got = 0;
  bool failed = false;
  task<void> operator()(const http::request& rq, http::response& rs) {
    ++calls;
    http::body_stream* body = rq.streamed_body();
    while (body != nullptr) {
      auto piece = co_await body->read();
      failed = !piece;
      if (!piece || piece->empty())
        break;
      got += piece->size();
    }
    (void)rs.write("read ");
    (void)rs.write_number(got);
  }
};
// Paths under /s/ stream, the others are awaited.
struct mixed_handler_type {
  int awaited = 0, streamed = 0;
  bool streams(const http::request_head& head) const noexcept {
    return head.target.starts_with("/s/");
  }
  task<void> operator()(const http::request&, http::response& rs) {
    ++awaited;
    (void)rs.write("awaited");
    co_return;
  }
  template <class Body, class Out>
  task<void> stream(const http::request_head&, Body&, Out& out) {
    ++streamed;
    (void)co_await out.write("streamed");
  }
};
template <class Handler>
using kind_lab = source_lab<Handler, fixed_storage<16384, 2>, fixed_storage<4096, 1>>;

constexpr std::string_view upload = "POST /up HTTP/1.1\r\nHost: example\r\nConnection: close\r\n"
                                    "Content-Length: 5\r\n\r\n";
constexpr std::string_view get_streamed =
    "GET /s/x HTTP/1.1\r\nHost: example\r\nConnection: close\r\n\r\n";
} // namespace

TEST_CASE("http sources: a pulling handler is called once its response has a buffer") {
  kind_lab<pulling_handler_type> lab;
  lab.responses.exhaust();
  session& peer = lab.open(std::string(upload) + "hello");
  lab.pass(seconds(20));
  CHECK_EQ(lab.world.h.calls, 0);
  lab.responses.recover();
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.ended_after(peer), 20);
  CHECK(peer.reply.starts_with(ok_line));
  CHECK(peer.reply.ends_with("read 5"));
  CHECK(lab.storage_back());
}

TEST_CASE("http sources: a pulling handler's wait ends at write_timeout, its handler unused") {
  kind_lab<pulling_handler_type> lab;
  lab.responses.exhaust();
  session& peer = lab.open(std::string(upload) + "hello");
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.ended_after(peer), 30);
  CHECK(peer.reply.empty());
  CHECK_EQ(lab.world.h.calls, 0);
  CHECK_EQ(lab.world.stats.timeouts, 1u);
}

TEST_CASE("http sources: the body a pulling handler reads is inside its response's time") {
  for (const std::int64_t rest_at : {25, 45}) {
    kind_lab<pulling_handler_type> lab;
    lab.world.cfg.body_timeout = seconds(100);
    lab.responses.exhaust();
    session& peer = lab.open(std::string(upload) + "he");
    lab.pass(seconds(20));
    lab.responses.recover();
    lab.pass(seconds(rest_at - 20));
    CHECK(!peer.ended);
    lab.say(peer, "llo");
    REQUIRE(lab.ends(peer));
    CHECK_EQ(lab.ended_after(peer), rest_at);
    CHECK_EQ(lab.world.h.got, 5u); // the read is not cut short, only its answer
    CHECK(!lab.world.h.failed);
    CHECK_EQ(count(peer.reply, "read 5"), rest_at < 30 ? 1u : 0u);
    CHECK_EQ(peer.reply.empty(), rest_at >= 30);
    CHECK(lab.storage_back());
  }
}

TEST_CASE("http sources: a pulled body's 408 is sent only while its response has time") {
  for (const std::int64_t timeout : {10, 30}) {
    kind_lab<pulling_handler_type> lab;
    lab.world.cfg.body_timeout = seconds(timeout);
    session& peer = lab.open(std::string(upload) + "he");
    REQUIRE(lab.ends(peer));
    CHECK_EQ(lab.ended_after(peer), timeout);
    CHECK_EQ(peer.reply.starts_with("HTTP/1.1 408 "), timeout < 30);
    CHECK_EQ(peer.reply.empty(), timeout == 30);
    CHECK(lab.storage_back());
  }
}

TEST_CASE("http sources: both kinds of a mixed handler wait for a buffer") {
  for (const std::string_view text : {get_close, get_streamed}) {
    kind_lab<mixed_handler_type> lab;
    lab.responses.exhaust();
    session& peer = lab.open(text);
    lab.pass(seconds(20));
    CHECK(!peer.ended);
    lab.responses.recover();
    REQUIRE(lab.ends(peer));
    CHECK_EQ(lab.ended_after(peer), 20);
    CHECK(peer.reply.starts_with(ok_line));
    CHECK(peer.reply.ends_with(text == get_close ? "awaited" : "streamed"));
    CHECK_EQ(lab.world.h.awaited, text == get_close ? 1 : 0);
    CHECK_EQ(lab.world.h.streamed, text == get_close ? 0 : 1);
    CHECK(lab.storage_back());
  }
}

TEST_CASE("http sources: both kinds of a mixed handler give up at write_timeout") {
  for (const std::string_view text : {get_close, get_streamed}) {
    kind_lab<mixed_handler_type> lab;
    lab.responses.exhaust();
    session& peer = lab.open(text);
    REQUIRE(lab.ends(peer));
    CHECK(peer.reply.empty());
    CHECK_EQ(lab.world.h.awaited, 0);
    CHECK(lab.world.stats.timeouts >= 1);
    lab.responses.recover();
    CHECK(lab.storage_back());
  }
}

TEST_CASE("http sources: a mixed handler's held response goes before the streamed one") {
  kind_lab<mixed_handler_type> lab; // the held response has the only buffer
  session& peer = lab.open(std::string(get_keep) + std::string(get_streamed));
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.ended_after(peer), 0);
  CHECK_EQ(count(peer.reply, ok_line), 2u);
  CHECK(peer.reply.find("awaited") < peer.reply.find("streamed"));
  CHECK(lab.storage_back());
}

// --- over the connection limit ---------------------------------------------------------

namespace {
// Hands out queued server ends, then reports the listener closed (which ends the server).
struct queued_listener {
  using stream_type = sim::legacy::stream;
  using endpoint_type = io::ipv4_endpoint;
  std::vector<sim::legacy::stream> queued;
  io::testing::ready<io::result<sim::legacy::stream>> accept(io::cancel_token = {}) {
    if (queued.empty())
      return {std::unexpected(io::error::closed)};
    sim::legacy::stream next = std::move(queued.front());
    queued.erase(queued.begin());
    return {std::move(next)};
  }
  io::ipv4_endpoint local_endpoint() const noexcept { return {}; }
};
} // namespace

TEST_CASE("http sources: a connection over the limit is refused by one try, never a wait") {
  for (const bool starved : {false, true})
    for (const unsigned lingering : {0u, 1u}) {
      source_lab<echo_handler, fixed_storage<16384, 2>, fixed_storage<4096, 1>> lab;
      lab.world.cfg.lingering_rejections = lingering;
      if (starved)
        lab.responses.exhaust();
      queued_listener inner;
      for (int each = 0; each < 2; ++each) {
        auto [client, server] = sim::legacy::make_stream_pair(lab.world.b);
        inner.queued.push_back(std::move(server));
        lab.sessions.emplace_back(std::move(client));
      }
      http::source_listener listener(std::move(inner), lab.request_source, lab.response_source);
      const std::size_t tries = lab.responses.failed_tries();
      REQUIRE(lab.world.run(http::serve_sources(listener, lab.world.ex, lab.world.ex, lab.world.h,
                                                lab.world.cfg, lab.world.stats, 1,
                                                lab.world.stop.token())));
      session &kept = lab.sessions.front(), &refused = lab.sessions.back();
      for (session* each : {&kept, &refused})
        lab.world.ex.spawn(lab.collect(&lab, each));
      REQUIRE(lab.ends(refused));
      CHECK_EQ(lab.ended_after(refused), 0);
      CHECK_EQ(lab.world.stats.rejected_connections, 1u);
      CHECK_EQ(refused.reply.starts_with("HTTP/1.1 503 Service Unavailable\r\n"), !starved);
      CHECK_EQ(count(refused.reply, "\r\nRetry-After: 1\r\n"), starved ? 0u : 1u);
      CHECK_EQ(refused.reply.empty(), starved);
      lab.pass(seconds(5));
      CHECK_EQ(lab.responses.failed_tries() - tries, starved ? 1u : 0u);
      CHECK_EQ(lab.response_source.acquires, 0); // no waiter
      CHECK_EQ(lab.request_source.acquires, 1);  // the kept connection's
      lab.responses.recover();
      lab.say(kept, get_close);
      REQUIRE(lab.ends(kept));
      CHECK(kept.reply.starts_with(ok_line));
      CHECK(lab.storage_back());
    }
}
