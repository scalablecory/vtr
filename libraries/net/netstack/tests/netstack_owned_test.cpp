// netstack_test: what a writer's owned buffers cost while its peer is slow, stalled or gone
// (tcp::connection::owned_room, decision 0117 amendment A1).
#include "netstack_test.hpp"

namespace {
// A download of owned writes (`buffer` bytes each, from `pool`) whose reader reads nothing
// for `stall`, then reads to EOF. `held_in_stall`: the pool's buffers out just before the
// reader starts (the TCP send queue's and the one the waiting write holds).
template <class Pool>
struct owned_download {
  Pool& pool;
  std::size_t pool_size, total, buffer;
  duration stall;
  std::size_t sent = 0, got = 0, writes = 0, held_in_stall = 0, writes_in_stall = 0,
              leases_back = 0;
  duration took{};
};
template <class Pool>
task<void> owned_send(net::tcp_stream& s, owned_download<Pool>& d) {
  while (d.sent < d.total) {
    lease buf = d.pool.try_acquire();
    VTR_ASSERT(!buf.empty());
    const auto n = static_cast<std::uint32_t>(std::min(d.buffer, d.total - d.sent));
    std::memset(buf.append(n).data(), 'x', n);
    auto c = co_await s.write_owned(std::move(buf));
    if (!c.status)
      co_return;
    d.leases_back += c.buffer.empty() ? 0 : 1; // a completed owned write returns none
    d.sent += n;
    ++d.writes;
  }
  (void)s.shutdown_write();
}
template <class Pool>
task<void> owned_receive(sim_network& n, net::tcp_stream& s, owned_download<Pool>& d) {
  if (d.stall > duration::zero()) {
    co_await n.ex.sleep_for(d.stall);
    d.held_in_stall = d.pool_size - d.pool.available();
    d.writes_in_stall = d.writes;
  }
  for (;;) {
    auto c = co_await s.read(d.pool.try_acquire());
    if (!c.status || *c.status == 0)
      co_return;
    d.got += *c.status;
  }
}
template <class Pool>
task<void> owned_download_run(stream_fixture& f, owned_download<Pool>& d) {
  auto [a, b] = co_await f.connect();
  const instant start = f.n.ex.now();
  co_await when_all(owned_send(a, d), owned_receive(f.n, b, d));
  d.took = f.n.ex.now() - start;
}
} // namespace

TEST_CASE("netstack: a reader that stops reading holds the writer's owned buffers to what its "
          "window took, plus one unsent") {
  // The receiver's window (8 KiB) takes four 2 KiB writes; then it closes. The writer's
  // queue must not fill its eight send ranges with buffers the peer cannot take.
  fixed_buffer_pool<2048, 64> pool; // first: outlives the leases the connections hold
  stream_fixture f(31);
  owned_download<decltype(pool)> d{pool, 64, 64u << 10, 2048, seconds(2)};
  REQUIRE(f.n.run(owned_download_run(f, d), seconds(60)));
  CHECK_EQ(d.got, d.total);
  CHECK_EQ(d.writes_in_stall, std::size_t{5}); // four the window took, one queued unsent
  CHECK(d.held_in_stall <= 2u); // that one, and the waiting write's (the four are acknowledged)
  CHECK(f.n.run_until([&] { return pool.available() == 64; }, seconds(10)));
}

TEST_CASE("netstack: owned writes shorter than a segment are copied, so a stalled reader holds "
          "none of their buffers") {
  // 200-byte writes (an event stream's flushes): copied into the send ring, each lease back
  // as its write completes; the writer waits on the ring once it and the window are full.
  fixed_buffer_pool<2048, 64> pool; // first: outlives the leases the connections hold
  stream_fixture f(31);
  owned_download<decltype(pool)> d{pool, 64, 64u << 10, 200, seconds(2)};
  REQUIRE(f.n.run(owned_download_run(f, d), seconds(60)));
  CHECK_EQ(d.got, d.total);
  CHECK(d.writes_in_stall * 200 >= 16384u - 200u); // the window and the ring took that much
  CHECK(d.held_in_stall <= 1u);                    // the waiting write's alone
  CHECK_EQ(d.leases_back, std::size_t{0});         // also from writes that waited for ring room
  CHECK(f.n.run_until([&] { return pool.available() == 64; }, seconds(10)));
}

namespace {
// Lent writes of 2 KiB from `pool` until one fails, into a peer that acknowledges nothing:
// the buffers out after `probe`, and when the write failed.
struct black_hole_run {
  buffer_pool& pool;
  std::uint32_t pool_size;
  duration probe;
  std::uint32_t held_at_probe = 0;
  std::size_t writes = 0;
  instant failed_at{};
  bool failed = false;
};
task<void> black_hole_send(net::tcp_stream& s, black_hole_run& r) {
  for (;;) {
    lease buf = r.pool.try_acquire();
    VTR_ASSERT(!buf.empty());
    std::memset(buf.append(2048).data(), 'x', 2048);
    bool ended = false;
    try {
      auto c = co_await s.write_owned(std::move(buf));
      ended = !c.status;
    } catch (const vtr::connection_failure&) { // retransmissions gave up: timed out
      ended = true;
    }
    if (ended)
      break;
    ++r.writes;
  }
  r.failed = true;
}
task<void> black_hole_probe(sim_network& n, black_hole_run& r) {
  co_await n.ex.sleep_for(r.probe);
  r.held_at_probe = r.pool_size - r.pool.available();
}
task<void> black_hole(stream_fixture& f, black_hole_run& r, instant* start) {
  auto [a, b] = co_await f.connect();
  f.n.hosts[1]->port.set_egress_delay(seconds(86'400)); // nothing b sends arrives
  *start = f.n.ex.now();
  co_await when_all(black_hole_send(a, r), black_hole_probe(f.n, r));
  r.failed_at = f.n.ex.now();
}
} // namespace

TEST_CASE("netstack: a peer that stops acknowledging holds lent writes to its window, until "
          "retransmission gives up and they come back") {
  fixed_buffer_pool<2048, 64> pool; // first: outlives the leases the connections hold
  stream_fixture f(33);
  black_hole_run r{pool, 64, seconds(5)};
  instant start{};
  REQUIRE(f.n.run(black_hole(f, r, &start), seconds(3600)));
  CHECK(r.failed);
  // The peer's window (8 KiB) went out unacknowledged: four 2 KiB writes in flight, one
  // queued unsent, the waiting write's; the eight send ranges are not filled.
  CHECK_EQ(r.writes, std::size_t{5});
  CHECK(r.held_at_probe <= 6u);
  const duration held = r.failed_at - start;
  std::fprintf(stderr, "  black hole: %u buffers held for %lld s\n", r.held_at_probe,
               static_cast<long long>(held.count_ms() / 1000));
  CHECK(held > seconds(60)); // twelve retransmissions, backing off to rto_max
  CHECK(f.n.run_until([&] { return pool.available() == 64; }, seconds(10)));
}

namespace {
// The byte at `i` of a stream: another one a buffer, a segment or a page further on.
std::byte told_byte(std::size_t i) noexcept {
  return static_cast<std::byte>((i ^ (i >> 8) ^ (i >> 13)) & 0xff);
}
struct closed_early {
  std::size_t buffers; // of 16 KiB, which the writer lends before it closes
  std::uint32_t back_after_close = 0;
  std::size_t got = 0;
  bool right = true;
};
// Lends and closes. The pool is the writer's own and ends with it, as a server's does.
task<void> lend_and_close(net::tcp_stream s, closed_early& r) {
  fixed_buffer_pool<16384, 16> pool;
  for (std::size_t n = 0, at = 0; n < r.buffers; ++n) {
    lease buf = pool.try_acquire();
    REQUIRE(!buf.empty());
    for (std::byte& b : buf.append(16384))
      b = told_byte(at++);
    REQUIRE((co_await s.write_owned(std::move(buf))).status.has_value());
  }
  CHECK(pool.available() < 16u); // so the case asks something
  s.close();
  r.back_after_close = pool.available();
  lease again[16]; // they are the program's again, which writes something else there
  for (std::uint32_t i = 0; i < r.back_after_close; ++i) {
    again[i] = pool.try_acquire();
    std::ranges::fill(again[i].append(16384), std::byte{0xee});
  }
}
task<void> hear_all(stream_fixture& f, net::tcp_stream& s, closed_early& r) {
  for (;;) {
    auto c = co_await s.read(f.pool.try_acquire());
    if (c.status.value_or(0) == 0)
      co_return;
    for (const std::byte b : c.buffer.bytes())
      r.right = r.right && b == told_byte(r.got++);
  }
}
task<void> closed_early_run(stream_fixture& f, closed_early& r) {
  auto [a, b] = co_await f.connect();
  co_await when_all(lend_and_close(std::move(a), r), hear_all(f, b, r));
}
void closes_early(std::size_t buffers, double loss) {
  sim::link_config link;
  link.latency = milliseconds(20);
  link.loss = loss;
  stream_fixture f(40 + buffers, link, 128 * 1024, 8192);
  closed_early r{buffers};
  REQUIRE(f.n.run(closed_early_run(f, r), seconds(300)));
  CHECK_EQ(r.back_after_close, 16u);
  CHECK_EQ(r.got, buffers * 16384);
  CHECK(r.right);
}
} // namespace

TEST_CASE("netstack: a closed stream has given every lent buffer back, and its peer still gets "
          "all of them") {
  // Up to twice what the window takes at first: some are acknowledged, in part too, and some
  // are unsent at the close. With losses what is sent again comes from the same place.
  for (const double loss : {0.0, 0.05})
    for (std::size_t buffers = 1; buffers <= 9; ++buffers)
      closes_early(buffers, loss);
#if !VTR_ALLOC_PAGES_FROM_NEW // (there the sanitizer finds what is kept)
  // And the stack's own pages, which hold them after the close, come back too.
  const std::size_t held = alloc::system_page_heap().gauge().held;
  for (int again = 0; again < 20; ++again)
    closes_early(4, 0.0);
  CHECK(alloc::system_page_heap().gauge().held < held + 64); // of 20 times 4 at least
#endif
}

TEST_CASE("netstack: owned writes pace a download at the window's rate, not a buffer per round "
          "trip") {
  // 16 KiB buffers (a response buffer's size) over a 1 ms link with a 128 KiB window.
  sim::link_config link;
  link.latency = milliseconds(1);
  fixed_buffer_pool<16384, 24> pool;
  stream_fixture f(32, link, 128 * 1024, 8192);
  owned_download<decltype(pool)> d{pool, 24, 8u << 20, 16384, duration::zero()};
  REQUIRE(f.n.run(owned_download_run(f, d), seconds(60)));
  CHECK_EQ(d.got, d.total);
  const double ms = static_cast<double>(d.took.ns) / 1e6;
  std::fprintf(stderr, "  owned download: %zu bytes in %.3f ms (virtual), %.1f MB/s\n", d.total, ms,
               static_cast<double>(d.total) / 1e3 / ms);
  CHECK(ms < 1000.0);
}
