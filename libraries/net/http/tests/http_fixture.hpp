// The server over simulated byte streams with a virtual clock, for the server's tests
// (http_test.cpp, http_entries_test.cpp): an echoing handler, a counting frame allocator,
// the fixture that runs a test's coroutine to completion, the exchanges a test makes over
// one connection, and a listener handing out queued connections.
#pragma once

#include <cstring>
#include <string>
#include <vector>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http/server.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;
using namespace vtr::time;

namespace {
// Answers "METHOD target body-length body", with an X-Path field; some paths pick the
// status or add a field too large for the head's room.
struct echo_handler {
  void operator()(const http::request& rq, http::response& rs) {
    if (rq.path() == "/missing") {
      rs.status = 404;
      rs.write("no\n");
      return;
    }
    if (rq.path() == "/close")
      rs.close = true;
    if (rq.path() == "/nocontent")
      rs.status = 204; // what the handler writes after this is dropped
    if (rq.path() == "/notmodified")
      rs.status = 304;
    if (rq.path() == "/reset")
      rs.status = 205;
    if (rq.path() == "/status600")
      rs.status = 600; // not a status code (RFC 9110 15)
    if (rq.path() == "/status99")
      rs.status = 99;
    if (rq.path() == "/status100")
      rs.status = 100; // interim: a client would take the next response as this one's
    if (rq.path() == "/status101")
      rs.status = 101;             // no upgrade is implemented
    if (rq.path() == "/bighead") { // more fields than the head's 512 bytes hold
      static const std::string big(600, 'v');
      rs.add_field("X-Big", big);
    }
    rs.add_field("X-Path", rq.path());
    rs.write(rq.method());
    rs.write(" ");
    rs.write(rq.target());
    rs.write(" ");
    rs.write_number(rq.body.size());
    rs.write(" ");
    rs.write({reinterpret_cast<const char*>(rq.body.data()), rq.body.size()});
  }
};

// The connections' frames, counted, from the default pool. GCC keeps each coroutine
// separate; Clang at -O2 merges a connection's coroutines into larger frames (HALO). Its
// aligned_requests are the blocks the connection's per-request pool took: a coroutine
// frame asks for `natural`, a single-instance pool for its block's alignment.
using frame_set = vtr::testing::counting_frames;

// A world with an executor, and what runs both.
struct simulated_world {
  simulated_world() : b(w), clock(w), ex(clock_ref(clock)) {}
  sim::world w;
  sim::io_backend b;
  sim::virtual_clock clock;
  exec::executor ex;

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
};

// One world (or one with hosts in it: rooms_below.hpp), the server's pools and config, and a client
// pool.
template <class Handler, std::size_t RespSize = 4096, class World = simulated_world>
struct fixture_t : World {
  using World::ex;
  using World::run_until;
  using World::w;
  frame_set* frames = nullptr; // the connections' frames when set, else the default pool
  fixed_buffer_pool<16384, 8> conn_pool;
  fixed_buffer_pool<RespSize, 8> resp_pool;
  fixed_buffer_pool<4096, 32> client_pool;
  http::server_config cfg;
  http::server_stats stats;
  Handler h;
  io::cancel_source stop;

  ~fixture_t() {
    // Stop lingering server connections before their streams and pools go away.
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
};

using fixture = fixture_t<echo_handler>;

// Writes `text` (at most `buffer`'s capacity) through `buffer` to `s`.
template <class Stream>
task<void> send_text(Stream& s, lease buffer, std::string_view text) {
  std::memcpy(buffer.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  (void)co_await io::write_all(s, std::move(buffer));
}

// Reads until EOF (or the deadline).
template <class F>
task<void> read_all(F& f, sim::legacy::stream& s, std::string* out, duration limit = seconds(120)) {
  io::cancel_source src;
  exec::executor::deadline dl(f.ex, src, f.ex.now() + limit);
  for (;;) {
    auto c = co_await s.read(f.client_pool.try_acquire(), src.token());
    if (!c.status || *c.status == 0)
      co_return;
    out->append(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.size());
  }
}

// Sends `text` (in pieces of `chunk` bytes, `gap` apart), optionally half-closes, and
// collects the reply until EOF.
template <class F>
task<void> exchange(F& f, std::string text, std::string* reply, std::size_t chunk = 0,
                    duration gap = {}, bool half_close = true) {
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  if (f.frames)
    f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                      f.stats, f.stop.token(), *f.frames));
  else
    f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                      f.stats, f.stop.token()));
  if (chunk == 0)
    chunk = text.size();
  for (std::size_t at = 0; at < text.size(); at += chunk) {
    co_await send_text(client, f.client_pool.try_acquire(),
                       std::string_view(text).substr(at, chunk));
    if (gap.ns)
      co_await f.ex.sleep_for(gap);
  }
  if (half_close)
    (void)client.shutdown_write();
  co_await read_all(f, client, reply);
}

// Hands out queued server ends, then reports the listener closed (which ends serve()).
struct queue_listener {
  using stream_type = sim::legacy::stream;
  using endpoint_type = io::ipv4_endpoint;
  std::vector<sim::legacy::stream> queued;
  io::testing::ready<io::result<sim::legacy::stream>> accept(io::cancel_token = {}) {
    if (queued.empty())
      return {std::unexpected(io::error::closed)};
    sim::legacy::stream s = std::move(queued.front());
    queued.erase(queued.begin());
    return {std::move(s)};
  }
  io::ipv4_endpoint local_endpoint() const noexcept { return {}; }
};
static_assert(io::stream_listener<queue_listener>);

[[maybe_unused]] std::size_t count(const std::string& s, std::string_view what) {
  std::size_t n = 0;
  for (auto p = s.find(what); p != std::string::npos; p = s.find(what, p + 1))
    ++n;
  return n;
}
} // namespace
