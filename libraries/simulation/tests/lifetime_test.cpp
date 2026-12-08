// Cancellation and lifetime suite (phase 1): inline completion, completion before, during
// and after suspension, abandoned operations, late completions, pool reuse. Runs against
// the simulated backend, whose slots behave like io_uring's.
#include <vtr/coro/detached.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/testing/testing.hpp>

#include <cstring>

using namespace vtr;

namespace {
struct env {
  sim::world w{11};
  sim::io_backend b{w};
  fixed_buffer_pool<256, 8> pool;
};

task<void> write_text(sim::stream& s, lease l, const char* text) {
  std::size_t n = std::strlen(text);
  std::memcpy(l.append(static_cast<std::uint32_t>(n)).data(), text, n);
  auto c = co_await s.write(std::move(l));
  VTR_ASSERT(c.status.has_value());
}

task<void> read_into(sim::stream& s, lease l, io::completion<std::size_t>* out) {
  *out = co_await s.read(std::move(l));
}
} // namespace

TEST_CASE("lifetime: completion before suspension is delivered inline") {
  env e;
  auto [a, b] = sim::make_stream_pair(e.b);
  CHECK(e.w.run(write_text(a, e.pool.try_acquire(), "hi")));
  // Let the data arrive, then read: the read completes without suspending.
  e.w.wait(vtr::time::instant::max());
  io::completion<std::size_t> c{std::unexpected(io::error::io_failure), {}};
  start_detached(read_into(b, e.pool.try_acquire(), &c));
  CHECK(c.status && *c.status == 2);
  CHECK_EQ(e.b.table().in_use(), 0u);
}

TEST_CASE("lifetime: completion during suspension resumes the reader") {
  env e;
  auto [a, b] = sim::make_stream_pair(e.b);
  io::completion<std::size_t> c{std::unexpected(io::error::io_failure), {}};
  start_detached(read_into(b, e.pool.try_acquire(), &c));
  CHECK(!c.status); // suspended
  CHECK_EQ(e.b.table().in_use(), 1u);
  CHECK(e.w.run(write_text(a, e.pool.try_acquire(), "data")));
  while (e.w.pending_events())
    e.w.wait(vtr::time::instant::max());
  CHECK(c.status && *c.status == 4);
  CHECK_EQ(e.b.table().in_use(), 0u);
}

TEST_CASE("lifetime: abandoned read keeps its buffer until terminal completion") {
  env e;
  auto [a, b] = sim::make_stream_pair(e.b);
  io::completion<std::size_t> c{std::unexpected(io::error::io_failure), {}};
  const auto before = e.pool.available();
  {
    auto t = read_into(b, e.pool.try_acquire(), &c);
    t.handle().resume(); // suspends in the read
    CHECK_EQ(e.pool.available(), before - 1);
  } // coroutine destroyed while the read is in flight
  CHECK_EQ(e.b.table().stats().abandoned, 1u);
  CHECK_EQ(e.pool.available(), before - 1); // not reclaimed yet: the operation owns it
  e.w.poll();                               // terminal (canceled) completion
  CHECK_EQ(e.pool.available(), before);
  CHECK_EQ(e.b.table().in_use(), 0u);
  // Data written afterwards is not consumed by the abandoned read.
  CHECK(e.w.run(write_text(a, e.pool.try_acquire(), "late")));
  while (e.w.pending_events())
    e.w.wait(vtr::time::instant::max());
  start_detached(read_into(b, e.pool.try_acquire(), &c));
  CHECK(c.status && *c.status == 4);
}

TEST_CASE("lifetime: late completion for a reused slot is ignored") {
  env e;
  auto& t = e.b.table();
  auto* s = t.allocate();
  auto stale = t.id_of(*s);
  t.release(*s);
  auto* s2 = t.allocate(); // same slot, new generation
  CHECK(s2 == s);
  e.b.complete_now(stale, 99); // a completion meant for the old operation
  CHECK(s2->state == io::slot_state::pending);
  CHECK_EQ(t.stats().stale_completions, 1u);
  t.release(*s2);
}

TEST_CASE("lifetime: cancel after data arrived but before resumption is not possible") {
  // Completion resumes the waiter synchronously inside poll(), so a cancel request issued by
  // the resumed coroutine itself finds no pending operation. This test pins that ordering.
  env e;
  auto [a, b] = sim::make_stream_pair(e.b);
  io::cancel_source src;
  io::completion<std::size_t> c{std::unexpected(io::error::io_failure), {}};
  struct reader {
    static task<void> run(sim::stream& s, lease l, io::cancel_source& src,
                          io::completion<std::size_t>* out) {
      *out = co_await s.read(std::move(l), src.token());
      src.request_cancel(); // no effect on the finished read
    }
  };
  start_detached(reader::run(b, e.pool.try_acquire(), src, &c));
  CHECK(e.w.run(write_text(a, e.pool.try_acquire(), "x")));
  while (e.w.pending_events())
    e.w.wait(vtr::time::instant::max());
  CHECK(c.status && *c.status == 1);
}

TEST_CASE("lifetime: pool exhaustion surfaces as no buffer, not a crash") {
  env e;
  auto [a, b] = sim::make_stream_pair(e.b);
  std::vector<lease> held;
  while (auto l = e.pool.try_acquire())
    held.push_back(std::move(l));
  CHECK(e.pool.try_acquire().empty());
  held.pop_back();
  CHECK(!e.pool.try_acquire().empty());
}

TEST_CASE("sim: a stream's trace does not depend on what ran earlier in the process") {
  // Device tags were a process-wide counter: a second identical world traced different
  // tags, so trace hashes depended on test order, not on the seed alone.
  auto run_once = [] {
    sim::world w(3);
    sim::io_backend b(w);
    fixed_buffer_pool<256, 8> pool;
    auto [x, y] = sim::make_stream_pair(b);
    io::completion<std::size_t> got{};
    auto rt = read_into(y, pool.try_acquire(), &got);
    rt.handle().resume();
    auto wt = write_text(x, pool.try_acquire(), "hello");
    wt.handle().resume();
    while (w.pending_events())
      w.wait(vtr::time::instant::max());
    VTR_ASSERT(got.status.has_value());
    return w.trace_hash();
  };
  const auto first = run_once();
  CHECK_EQ(run_once(), first);
}

TEST_CASE("sim: same seed gives the same trace, different seed differs") {
  auto run_once = [](std::uint64_t seed) {
    sim::world w(seed);
    sim::io_backend b(w);
    fixed_buffer_pool<2048, 64> pool;
    sim::ethernet_segment seg(
        b, {vtr::time::microseconds(10), vtr::time::microseconds(50), 0.2, 0.1, 0.05});
    sim::packet_port p1(seg, {{2, 0, 0, 0, 0, 1}}), p2(seg, {{2, 0, 0, 0, 0, 2}});
    for (int i = 0; i < 200; ++i) {
      auto l = pool.try_acquire();
      l.append(60 + static_cast<std::uint32_t>(i));
      (void)p1.try_transmit(std::move(l));
      w.wait(vtr::time::instant::max());
    }
    while (w.pending_events())
      w.wait(vtr::time::instant::max());
    return std::pair{w.trace_hash(), p2.stats().rx_frames};
  };
  auto a = run_once(7), b = run_once(7), c = run_once(8);
  CHECK(a == b);
  CHECK(a.first != c.first);
  CHECK(a.second < 240u); // losses happened
}
