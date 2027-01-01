// The read that stays under way beside an answer (http_kept_read_test.cpp), over io_uring's
// sockets on the loopback address: one receive for each request.
#include "counted_site.hpp"

#include <cstring>
#include <string_view>
#include <utility>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/stream_adapters.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/buffer_ring.hpp>
#include <vtr/uring/exchange.hpp>
#include <vtr/uring/net.hpp>

using namespace vtr;

namespace {

struct loopback {
  loopback() { VTR_ASSERT(ring.init().has_value()); }
  uring::ring ring;
  uring::monotonic_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  paged_buffer_pool<> conn_pool{16384}, resp_pool{4096}, client_pool{4096};
  http::server_config cfg;
  http::server_stats stats;
  alloc::arena_memory memory;
  waits_first handler{&ex};
  unsigned reads = 0;
  std::size_t body = 0;

  template <class Make>
  task<void> server(uring::tcp_listener& at, Make make) {
    auto got = co_await at.accept();
    REQUIRE(got.has_value());
    auto way = counts_reads(make(std::move(*got)), reads);
    co_await http::serve_connection(std::move(way), ex, conn_pool, resp_pool, handler, cfg, stats,
                                    {}, default_frames, memory);
  }
  task<void> client(io::ipv4_endpoint to, int times) {
    auto got = co_await uring::connect(ring, to);
    REQUIRE(got.has_value());
    io::legacy_stream<uring::tcp_stream> way(std::move(*got));
    body = co_await asks_by_turns(way, client_pool, times);
  }
  // Five requests to a server whose stream `make` makes of the socket.
  template <class Make>
  void five(Make make) {
    auto at = uring::tcp_listener::listen(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
    exec::run(ex, both(server(at, make), client(at.local_endpoint(), 5)), ring);
    CHECK_EQ(body, 20u);
    CHECK_EQ(reads, 7u); // (counted_site.hpp)
  }
  static task<void> both(task<void> one, task<void> other) {
    co_await when_all(std::move(one), std::move(other));
  }

  // The same with a handler whose connections rest, and a client that asks again only once the
  // server's one buffer is back in its pool.
  struct rests_soon : waits_first {
    [[nodiscard]] time::duration quiet_after() const noexcept { return time::milliseconds(5); }
  };
  fixed_buffer_pool<16384, 1> its_buffer;
  rests_soon resting{{&ex}};
  int rested = 0;

  template <class Make>
  task<void> resting_server(uring::tcp_listener& at, Make make) {
    auto got = co_await at.accept();
    REQUIRE(got.has_value());
    co_await http::serve_connection(make(std::move(*got)), ex, its_buffer, resp_pool, resting, cfg,
                                    stats, {}, default_frames, memory);
  }
  task<void> patient_client(io::ipv4_endpoint to) {
    auto got = co_await uring::connect(ring, to);
    REQUIRE(got.has_value());
    io::legacy_stream<uring::tcp_stream> way(std::move(*got));
    for (int n = 0; n < 4; ++n) {
      const bool answered = co_await asks_once(way, client_pool, body);
      CHECK(answered);
      for (int waits = 0; waits < 5000 && its_buffer.try_acquire().empty(); ++waits)
        (void)co_await ex.sleep_for(time::milliseconds(1));
      rested += its_buffer.try_acquire().empty() ? 0 : 1;
    }
    (void)way.shutdown_write();
  }
  template <class Make>
  void four_with_pauses(Make make) {
    auto at = uring::tcp_listener::listen(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
    exec::run(ex, both(resting_server(at, make), patient_client(at.local_endpoint())), ring);
    CHECK_EQ(body, 16u);
    CHECK_EQ(rested, 4);
  }
};

} // namespace

TEST_CASE("http kept read: over an io_uring socket each request is one receive, and none is "
          "canceled") {
  loopback net;
  net.five(
      [](uring::tcp_stream got) { return io::legacy_stream<uring::tcp_stream>(std::move(got)); });
}

TEST_CASE("http kept read: the same over an exchange stream, whose reads nobody may give up") {
  loopback net;
  paged_buffer_pool<> pool(4096);
  uring::buffer_ring buffers(net.ring, pool, {.entries = 8});
  net.five([&](uring::tcp_stream got) {
    return io::stream_as_byte_stream<uring::tcp_exchange_stream>(
        uring::tcp_exchange_stream(std::move(got), buffers));
  });
}

TEST_CASE("http kept read: over an io_uring socket a quiet connection gives its buffer back, and "
          "is answered when it asks again") {
  {
    loopback net;
    net.four_with_pauses(
        [](uring::tcp_stream got) { return io::legacy_stream<uring::tcp_stream>(std::move(got)); });
  }
  loopback net;
  paged_buffer_pool<> pool(4096);
  uring::buffer_ring buffers(net.ring, pool, {.entries = 8});
  net.four_with_pauses([&](uring::tcp_stream got) {
    return io::stream_as_byte_stream<uring::tcp_exchange_stream>(
        uring::tcp_exchange_stream(std::move(got), buffers));
  });
}
