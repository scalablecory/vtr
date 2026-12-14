// Application data through a connected tls::stream pair over simulated streams: a 16 KiB
// write with flush and the reads that take it, per iteration (sealing, the pump, the
// transport, opening in place and the copy out), with AES-128-GCM (the portable path).
#include "rig.hpp"
#include <cstring>
#include <vtr/bench/bench.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;

namespace {

using client_side = rig::side<rig::client_t, sim::stream>;
using server_side = rig::side<rig::server_t, sim::stream>;

// A failure ends the run with `ok` false (the run checks only that it completed).
template <class State>
task<void> shake(State& s, bool* ok) {
  try {
    *ok = co_await s.handshake();
  } catch (const vtr::failure&) {
    *ok = false;
  }
}

task<void> transfer(client_side& c, server_side& s, std::uint64_t n, bool* ok) {
  rig::bytes out(16384), in(16384);
  for (std::uint64_t i = 0; i < n; ++i) {
    out[0] = static_cast<std::byte>(i);
    auto region = lease::borrow(out);
    region.set_region(0, static_cast<std::uint32_t>(out.size()));
    auto w = co_await c.state.write(std::move(region), {}, io::write_option::flush);
    if (!w.status)
      co_return;
    std::size_t got = 0;
    while (got < out.size()) {
      auto r = co_await s.state.read(lease::borrow(in), {});
      if (!r.status || *r.status == 0)
        co_return;
      got += *r.status;
    }
  }
  *ok = true;
}

task<void> run(client_side& c, server_side& s, std::uint64_t n, bool* ok) {
  bool hc = false, hs = false;
  co_await when_all(shake(c.state, &hc), shake(s.state, &hs));
  if (hc && hs)
    co_await transfer(c, s, n, ok);
  c.state.close();
  s.state.close();
  co_await c.state.quiesce();
  co_await s.state.quiesce();
}

} // namespace

BENCHMARK("tls-stream: 16 KiB written with flush and read, over a simulated stream", n) {
  sim::world w(1);
  sim::io_backend b(w);
  rig::credentials keys;
  auto [x, y] = sim::make_stream_pair(b);
  client_side c(keys.client_config(), std::move(x));
  server_side s(keys.server_config(), std::move(y));
  bool ok = false;
  bench::do_not_optimize(w.run(run(c, s, bench::size<std::uint64_t>(n < 4 ? n : 4, n), &ok)));
  bench::do_not_optimize(ok);
}

VTR_BENCH_MAIN
