// Application data through a connected tls::stream pair over simulated streams, with
// AES-128-GCM (the portable path). Per iteration, one write with flush and the reads that
// take it: sealing, the pump, the transport, opening in place and the copy out.
//
// The record-path cases (decision 0217's "Acceptance condition") run the server over
// `tls::with_quic_option<P>` and over `P` itself, each at a full record (16 KiB) and a small
// one (256 bytes), with the server receiving (the client writes) and the server writing:
// the option's connection carries QUIC state and tests a handler pointer in each `receive`
// and `write`, and these cases show what that costs a TCP connection that never uses QUIC.
// Each run also makes one handshake, which the calibrated iteration count amortizes.
#include "rig.hpp"
#include <cstring>
#include <vtr/bench/bench.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/tls/provider.hpp>

using namespace vtr;

namespace {

using client_side = rig::side<rig::client_t, sim::stream>;
using server_side = rig::side<rig::server_t, sim::stream>;
using option_provider = tls::with_quic_option<rig::provider>;
using option_side = rig::side<tls::server<option_provider, rig::signer>, sim::stream>;

// A failure ends the run with `ok` false (the run checks only that it completed).
template <class State>
task<void> shake(State& s, bool* ok) {
  try {
    *ok = co_await s.handshake();
  } catch (const vtr::failure&) {
    *ok = false;
  }
}

// `n` writes of `size` bytes from `from`, each flushed and read whole by `to`.
template <class From, class To>
task<void> transfer(From& from, To& to, std::size_t size, std::uint64_t n, bool* ok) {
  rig::bytes out(size), in(16384);
  for (std::uint64_t i = 0; i < n; ++i) {
    out[0] = static_cast<std::byte>(i);
    auto region = lease::borrow(out);
    region.set_region(0, static_cast<std::uint32_t>(out.size()));
    auto w = co_await from.state.write(std::move(region), {}, io::write_option::flush);
    if (!w.status)
      co_return;
    std::size_t got = 0;
    while (got < out.size()) {
      auto r = co_await to.state.read(lease::borrow(in), {});
      if (!r.status || *r.status == 0)
        co_return;
      got += *r.status;
    }
  }
  *ok = true;
}

// Which side writes: the client (the server's `receive` path) or the server (its `write`).
enum class writer : std::uint8_t { client, server };

template <class Server>
task<void> run(client_side& c, Server& s, writer w, std::size_t size, std::uint64_t n, bool* ok) {
  bool hc = false, hs = false;
  co_await when_all(shake(c.state, &hc), shake(s.state, &hs));
  if (hc && hs) {
    if (w == writer::client)
      co_await transfer(c, s, size, n, ok);
    else
      co_await transfer(s, c, size, n, ok);
  }
  c.state.close();
  s.state.close();
  co_await c.state.quiesce();
  co_await s.state.quiesce();
}

// One run of `n` iterations (4 in the smoke run) with the server over `Server`'s provider.
template <class Server, class SP>
void exchange(writer w, std::size_t size, std::uint64_t n) {
  sim::world world(1);
  sim::io_backend b(world);
  rig::credentials keys;
  auto [x, y] = sim::make_stream_pair(b);
  client_side c(keys.client_config(), std::move(x));
  Server s(keys.server_config<SP>(), std::move(y));
  bool ok = false;
  bench::do_not_optimize(
      world.run(run(c, s, w, size, bench::size<std::uint64_t>(n < 4 ? n : 4, n), &ok)));
  bench::do_not_optimize(ok);
}

} // namespace

BENCHMARK("tls-stream record path: server receives 16 KiB, P", n) {
  exchange<server_side, rig::provider>(writer::client, 16384, n);
}
BENCHMARK("tls-stream record path: server receives 16 KiB, with_quic_option<P>", n) {
  exchange<option_side, option_provider>(writer::client, 16384, n);
}
BENCHMARK("tls-stream record path: server writes 16 KiB, P", n) {
  exchange<server_side, rig::provider>(writer::server, 16384, n);
}
BENCHMARK("tls-stream record path: server writes 16 KiB, with_quic_option<P>", n) {
  exchange<option_side, option_provider>(writer::server, 16384, n);
}
BENCHMARK("tls-stream record path: server receives 256 B, P", n) {
  exchange<server_side, rig::provider>(writer::client, 256, n);
}
BENCHMARK("tls-stream record path: server receives 256 B, with_quic_option<P>", n) {
  exchange<option_side, option_provider>(writer::client, 256, n);
}
BENCHMARK("tls-stream record path: server writes 256 B, P", n) {
  exchange<server_side, rig::provider>(writer::server, 256, n);
}
BENCHMARK("tls-stream record path: server writes 256 B, with_quic_option<P>", n) {
  exchange<option_side, option_provider>(writer::server, 256, n);
}

VTR_BENCH_MAIN
