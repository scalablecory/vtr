// The simulated twin's setup for http2's server and client adapters: a world, its virtual
// clock and an executor, the pools, the configs and stats, a handler of type `H`, and the
// run loops; a response's storage (slot), and a peer driven by hand (raw_peer). Shared by
// http2_adapter_test.cpp and http2_awaited_test.cpp.
#pragma once

#include <cstring>
#include <string>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http2/client.hpp>
#include <vtr/http2/server.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>

namespace http2_twin {

using namespace vtr;
using namespace vtr::time;
using client_t = http2::client<sim::legacy::stream, exec::executor>;

// `ConnBuffer`: the size of the server's connection buffers (a frame of the default
// SETTINGS_MAX_FRAME_SIZE fits the default; a smaller one takes long frames in pieces).
// `Responses`: how many response buffers there are.
template <class H, std::size_t ConnBuffer = 32768, std::size_t Responses = 6>
struct fixture_t {
  explicit fixture_t(sim::legacy::stream_config sc = {}, std::uint64_t seed = 1)
      : w(seed), b(w), clock(w), ex(clock_ref(clock)), stream_cfg(sc) {
    scfg.limits.max_body = 30000;
  }
  sim::world w;
  sim::io_backend b;
  sim::virtual_clock clock;
  exec::executor ex;
  sim::legacy::stream_config stream_cfg;
  fixed_buffer_pool<ConnBuffer, 12> conn_pool;
  fixed_buffer_pool<65536, Responses> resp_pool;
  fixed_buffer_pool<32768, 2> client_pool;
  http2::server_config scfg;
  http2::server_stats sstats;
  http2::client_config ccfg;
  http2::client_stats cstats;
  H h;
  io::cancel_source stop;

  ~fixture_t() {
    stop.request_cancel();
    run_until([this] { return ex.stats().live_tasks == 0; }, seconds(60));
  }
  bool run(task<void> t, duration limit = seconds(600)) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* hk) noexcept { static_cast<hook_t*>(hk)->done = true; };
    start_detached(std::move(t), &hook);
    return run_until([&] { return hook.done; }, limit);
  }
  template <class Done>
  bool run_until(Done&& done, duration limit) {
    const instant end = w.now() + limit;
    while (!done()) {
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      progress |= w.poll();
      if (progress)
        continue;
      const instant d = std::min(ex.next_timer(), w.next_event());
      if (d == instant::max() || d > end)
        return false;
      w.wait(d);
    }
    return true;
  }
  sim::legacy::stream serve() {
    auto [client, server] = sim::legacy::make_stream_pair(b, stream_cfg);
    ex.spawn(http2::serve_connection(std::move(server), ex, conn_pool, resp_pool, h, scfg, sstats,
                                     stop.token()));
    return std::move(client);
  }
};

// A response's storage: its body, and the arena its fields and trailers go into (over a
// room of `arena_bytes` past its header, drawing on no memory beyond it). Not moved once
// built (the response refers to both).
struct slot {
  explicit slot(std::size_t arena_bytes = 4096)
      : room(alloc::arena::header_bytes + arena_bytes), arena(room) {
    r.body_storage = body;
    r.arena = &arena;
  }
  slot(const slot&) = delete;
  std::vector<std::byte> body = std::vector<std::byte>(250000);
  std::vector<std::byte> room;
  alloc::arena arena;
  http2::client_response r;
  [[nodiscard]] std::string text() const {
    return {reinterpret_cast<const char*>(body.data()), r.body_size};
  }
};

// "name: value\n" per field of `r`, then per trailer.
inline std::string head(const http2::client_response& r) {
  std::string out;
  for (const auto list : {r.fields, r.trailers})
    for (const http::field& f : list)
      out.append(f.name).append(": ").append(f.value).append("\n");
  return out;
}

inline task<void> exchange(client_t& c, std::span<const http2::client_request> rq,
                           std::span<http2::client_response> rs, bool* ok) {
  *ok = co_await c.exchange(rq, rs);
}
inline task<void> close(client_t& c) { co_await c.close(); }

inline std::span<const std::byte> as_bytes(std::string_view s) {
  return std::as_bytes(std::span(s.data(), s.size()));
}

// A peer driven by hand: an http2::connection of one side over a simulated stream, for
// what the client adapter cannot send (request trailers, a reset) or the server adapter
// does not (response trailers).
struct raw_peer {
  // `base`: the settings it offers (its windows), its side set from `side`.
  raw_peer(sim::legacy::stream& s, http2::role side, http2::config base = {})
      : stream(&s), cfg(make(side, base)) {}
  static http2::config make(http2::role side, http2::config c) {
    c.side = side;
    return c;
  }
  sim::legacy::stream* stream;
  http2::config cfg;
  http2::stats st;
  http2::connection_storage<> store;
  http2::connection c{cfg, store.view(), st};
  std::vector<std::byte> out = std::vector<std::byte>(65536), in = std::vector<std::byte>(65536);
  std::size_t used = 0, have = 0;
  std::span<std::byte> spare() { return std::span(out).subspan(used); }
  void take(std::size_t n) {
    std::memmove(in.data(), in.data() + n, have - n);
    have -= n;
  }
};

inline task<bool> flush(raw_peer& p) {
  p.used += p.c.write_control(p.spare());
  lease bytes = lease::borrow(std::span(p.out.data(), p.used));
  bytes.commit(static_cast<std::uint32_t>(p.used));
  p.used = 0;
  auto w = co_await io::write_all(*p.stream, std::move(bytes));
  co_return w.status.has_value();
}
inline task<bool> read_some(raw_peer& p, io::cancel_token stop) {
  lease r = lease::borrow(std::span(p.in).subspan(p.have));
  auto c = co_await p.stream->read(std::move(r), stop);
  if (!c.status || *c.status == 0)
    co_return false;
  p.have += *c.status;
  co_return true;
}

} // namespace http2_twin
