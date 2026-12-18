#include <vtr/bench/bench.hpp>
#include <vtr/io/stream_adapters.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/exchange_stream.hpp>
#include <vtr/sim/stream.hpp>
#include <vtr/sim/world.hpp>

#include <cstring>

using namespace vtr;

BENCHMARK("simulation: schedule and run one event", n) {
  sim::world w(1);
  std::uint64_t ran = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    w.after(time::microseconds(1), [&ran] { ++ran; });
    w.wait(time::instant::max());
  }
  bench::do_not_optimize(ran);
}

BENCHMARK("simulation: rng next", n) {
  sim::rng r(1);
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(r.next());
}

// One transfer per iteration: a write of `transfer_bytes` on one end, awaited, then a read
// of it on the other, through the simulator's events. The same loop over each stream form:
// the byte_stream sim::stream, the stream.hpp exchange stream, and each through the adapter
// to the other's concept.
namespace {

constexpr std::size_t transfer_bytes = 1024;
using pool_type = fixed_buffer_pool<2048, 16>;

// The byte_stream form: the writer lends a borrowed lease over the same bytes each time
// (no copy into a pool buffer, as the stream form lends a span), the reader passes a
// pool buffer to fill.
template <class S>
task<void> byte_stream_loop(S& writer, S& reader, buffer_pool& pool, std::uint64_t count,
                            std::uint64_t& got) {
  static_storage<transfer_bytes> data;
  std::memset(data.bytes, 0x5a, sizeof data.bytes);
  for (std::uint64_t i = 0; i < count; ++i) {
    lease out = data.borrow();
    out.commit(transfer_bytes);
    io::completion<std::size_t> sent = co_await writer.write(std::move(out));
    bench::do_not_optimize(sent.status);
    std::size_t have = 0;
    while (have < transfer_bytes) {
      io::completion<std::size_t> in = co_await reader.read(pool.try_acquire());
      have += *in.status;
    }
    got += have;
  }
}

// The stream.hpp form: the writer lends a span, the reader is given leases.
template <class S>
task<void> stream_loop(S& writer, S& reader, std::uint64_t count, std::uint64_t& got) {
  static_storage<transfer_bytes> data;
  std::memset(data.bytes, 0x5a, sizeof data.bytes);
  for (std::uint64_t i = 0; i < count; ++i) {
    io::outcome<void> sent = co_await writer.write(data.bytes);
    bench::do_not_optimize(sent);
    std::size_t have = 0;
    while (have < transfer_bytes) {
      io::outcome<lease> in = co_await reader.read();
      have += (*in).size();
    }
    got += have;
  }
}

} // namespace

// No name contains another, so each is selected alone by `--filter` (tools/perf/insn.py).
BENCHMARK("simulation stream: 1 KiB transfer, sim::stream native", n) {
  sim::world w(1);
  sim::io_backend backend(w);
  pool_type pool;
  auto [a, b] = sim::make_stream_pair(backend, {});
  std::uint64_t got = 0;
  w.run(byte_stream_loop(a, b, pool, n, got));
  bench::do_not_optimize(got);
}

BENCHMARK("simulation stream: 1 KiB transfer, exchange_stream native", n) {
  sim::world w(1);
  sim::io_backend backend(w);
  pool_type pool_a, pool_b;
  auto [a, b] = sim::make_exchange_pair(backend, pool_a, pool_b, {});
  std::uint64_t got = 0;
  w.run(stream_loop(a, b, n, got));
  bench::do_not_optimize(got);
}

BENCHMARK("simulation stream: 1 KiB transfer, sim::stream through byte_stream_as_stream", n) {
  using adapted = io::byte_stream_as_stream<sim::stream, buffer_pool>;
  sim::world w(1);
  sim::io_backend backend(w);
  pool_type pool;
  auto [x, y] = sim::make_stream_pair(backend, {});
  adapted a(std::move(x), pool), b(std::move(y), pool);
  std::uint64_t got = 0;
  w.run(stream_loop(a, b, n, got));
  bench::do_not_optimize(got);
}

BENCHMARK("simulation stream: 1 KiB transfer, exchange_stream through stream_as_byte_stream", n) {
  using adapted = io::stream_as_byte_stream<sim::exchange_stream>;
  sim::world w(1);
  sim::io_backend backend(w);
  pool_type pool_a, pool_b, pool;
  auto [x, y] = sim::make_exchange_pair(backend, pool_a, pool_b, {});
  adapted a(std::move(x)), b(std::move(y));
  std::uint64_t got = 0;
  w.run(byte_stream_loop(a, b, pool, n, got));
  bench::do_not_optimize(got);
}

VTR_BENCH_MAIN
