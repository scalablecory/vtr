// What the HTTP/3 connection holds, over a quic::connection whose memory comes from pools
// (quic/connection_memory.hpp): while it is idle, while 1, 100, 1,000 and 10,000 requests are open
// on it, and while a client opens requests and resets them without end.
#include <array>
#include <cstdio>
#include <string>
#include <vector>
#include <vtr/allocators/pool.hpp>
#include <vtr/arena/testing/memory.hpp>

#include "http3_fixture.hpp"

using namespace http3_fixture;

namespace {

constexpr std::size_t ring = 1024; // small: a response of a few octets has one until it is taken
using pooled = qt::pooled_connection_storage<ring, 4096>;

// The server's memory counted: HTTP/3's own, and QUIC's rings. QUIC's records come from
// alloc::default_pool, as the client's do.
struct counted : basic_fixture<pooled> {
  counted() {
    net.scfg->max_streams_bidi = vtr::quic::no_stream_limit;
    net.reconfigure_server();
    server.emplace(net.server, own.memory(), h3::config{});
    net.most_at_once = 4096; // a packet has ten of these requests
  }

  vtr::alloc::testing::test_memory own{nullptr, 1024};

  [[nodiscard]] std::size_t rings() { return net.ss.front().rings.stats().live_bytes / ring; }
  // Blocks of both ends' QUIC records.
  static std::uint64_t records() {
    const vtr::alloc::pool_stats s = vtr::alloc::default_pool::stats();
    return s.allocations - s.frees;
  }

  // Opens as many requests as `many` and the server's credit allow, each ended, without send():
  // that looks at every stream that there is.
  std::size_t open_requests(std::size_t many) {
    if (request_.empty())
      request_ = headers(0, {{":method", "GET"},
                             {":scheme", "https"},
                             {":authority", "example.com"},
                             {":path", "/"}});
    for (std::size_t n = 0; n < many; ++n) {
      const auto id = net.client.open_stream(vtr::quic::stream_kind::bidi);
      if (!id)
        return n;
      REQUIRE(net.client.write(*id, request_, vtr::io::flush | vtr::io::end).value_or(0) ==
              request_.size());
    }
    return many;
  }
  // `many` requests open and with the handler; the round trips that it took.
  std::size_t open_all(std::size_t many) {
    std::size_t open = 0, rounds = 0;
    offered.clear();
    for (; open < many && rounds < 100; ++rounds) {
      open += open_requests(many - open);
      settle();
    }
    CHECK_EQ(offered.size(), many);
    return rounds;
  }
  void answer_all() {
    for (const stream_id id : offered) {
      CHECK(server->respond(id, 200, {}, text("ok")));
      server->release(id);
    }
    settle();
  }

private:
  std::vector<std::byte> request_;
};

} // namespace

TEST_CASE("http3 memory: an idle connection holds no request's record and no ring, also after "
          "1,000 requests at once") {
  counted fx;
  REQUIRE(fx.start());
  fx.settle();
  CHECK_EQ(fx.rings(), 0u);
  const std::size_t fresh = fx.own.live_bytes;
  (void)fx.open_all(1);
  fx.answer_all();
  const std::size_t idle = fx.own.live_bytes;
  CHECK(idle <= fresh + 256); // the block that our QPACK streams write through stays
  const std::uint64_t records = counted::records();
  std::printf("idle: %zu bytes of HTTP/3's\n", idle);
  for (const std::size_t many : {1u, 100u, 1000u}) {
    (void)fx.open_all(many);
    const std::size_t each = (fx.own.live_bytes - idle) / many;
    std::printf("%zu open: %zu bytes of HTTP/3's each, %zu rings\n", many, each, fx.rings());
    CHECK(each >= 256);
    CHECK(each <= 2560);      // the record, and the head's arena
    CHECK_EQ(fx.rings(), 0u); // what has been read needs none
    fx.answer_all();
    for (const stream_id id : fx.offered)
      CHECK(fx.fin[id]);
    CHECK_EQ(fx.own.live_bytes, idle);
    CHECK_EQ(fx.rings(), 0u);
    CHECK_EQ(counted::records(), records);
  }
}

TEST_CASE("http3 memory: 10,000 requests are open at once on one connection and all are answered") {
  counted fx;
  REQUIRE(fx.start());
  CHECK(fx.open_all(10'000) <= 9); // 100 first, and each round trip doubles them
  fx.answer_all();
  std::size_t answered = 0;
  for (const stream_id id : fx.offered)
    answered += fx.fin[id] && !fx.received[id].empty();
  CHECK_EQ(answered, 10'000u);
}

TEST_CASE("http3 memory: a client that opens and resets requests without end makes the server hold "
          "no more than its first credit") {
  counted fx;
  REQUIRE(fx.start());
  fx.settle();
  const std::size_t idle = fx.own.live;
  std::size_t most = 0;
  std::size_t opened = 0;
  std::vector<stream_id> open;
  for (int round = 0; round < 200; ++round) {
    while (const auto id = fx.net.client.open_stream(vtr::quic::stream_kind::bidi)) {
      // A head that is cut.
      REQUIRE(
          fx.net.client.write(*id, varint(h3::frame_type::headers), vtr::io::flush).has_value());
      open.push_back(*id);
    }
    fx.settle(vtr::time::milliseconds(50));
    most = std::max(most, fx.own.live - idle);
    for (const stream_id id : open)
      REQUIRE(fx.net.client.reset_stream(id, 7).has_value());
    opened += open.size();
    open.clear();
    fx.settle(vtr::time::milliseconds(50));
  }
  fx.settle();
  CHECK(opened >= 5000);
  CHECK(most >= 100);
  CHECK(most <= 1000);            // blocks: a few for each
  CHECK(fx.own.live <= idle + 1); // and the block that our QPACK streams write through
  CHECK_EQ(fx.rings(), 0u);
  CHECK(fx.net.server.state() == vtr::quic::conn_state::established);
}
