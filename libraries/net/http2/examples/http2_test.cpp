// A test of station.hpp's handler over HTTP/2 without a network or a real clock: this
// library's client asks the server over a simulated connection on virtual time, several
// requests on one connection at once.
#include "station.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <print>
#include <string_view>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http2/client.hpp>
#include <vtr/http2/server.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>

namespace {

namespace http2 = vtr::http2;
using station_client = http2::client<vtr::sim::legacy::stream, vtr::exec::executor>;

// guide: world
// A simulated network and clock, the server's memory and settings, and the handler.
struct bench {
  vtr::sim::world world;
  vtr::sim::io_backend network{world};
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> buffers{16384}; // the server's: a longer frame comes in pieces
  vtr::paged_buffer_pool<> client_buffers{16384 + 9}; // a whole frame and its header
  vtr::paged_buffer_pool<> answers{4096};
  http2::server_config config;
  http2::server_stats stats;
  station handler;
  vtr::io::cancel_source stop; // ends the server's connections

  // Runs the executor and the simulated world until `done` holds, or until nothing is
  // left to happen; false then.
  template <class Done>
  bool run_until(Done done) {
    while (!done()) {
      bool moved = executor.fire_timers() > 0;
      moved |= executor.run_ready(64) > 0;
      moved |= world.poll();
      if (moved)
        continue;
      const vtr::time::instant next = std::min(executor.next_timer(), world.next_event());
      if (next == vtr::time::instant::max())
        return false;
      world.wait(next);
    }
    return true;
  }
};
// guide: end

const char* said(http2::outcome result) {
  switch (result) {
  case http2::outcome::pending:
    return "pending";
  case http2::outcome::complete:
    return "complete";
  case http2::outcome::reset:
    return "reset";
  case http2::outcome::refused:
    return "refused";
  case http2::outcome::too_large:
    return "too large";
  case http2::outcome::failed:
    return "failed";
  }
  return "?";
}

// guide: ask
// Asks four things at once on one connection, then asks again after the server stopped.
vtr::task<void> ask(bench& b, bool& done) {
  auto [ours, server] = vtr::sim::legacy::make_stream_pair(b.network);
  b.executor.spawn(http2::serve_connection(std::move(server), b.executor, b.buffers, b.answers,
                                           b.handler, b.config, b.stats, b.stop.token()));
  const http2::client_config config;
  http2::client_stats stats;
  station_client client(ours, b.executor, b.client_buffers, config, stats);

  constexpr std::array<std::string_view, 4> paths = {"/reading", "/log?rows=3", "/log?rows=100000",
                                                     "/weather"};
  std::array<http2::client_request, paths.size()> requests;
  std::array<http2::client_response, paths.size()> responses;
  std::vector<std::byte> room(paths.size() * 65536); // each body's, 64 KiB
  vtr::alloc::page_supply memory;
  vtr::alloc::arena fields{memory}; // the responses' fields, kept until released
  for (std::size_t i = 0; i < paths.size(); ++i) {
    requests[i].authority = "station.local";
    requests[i].path = paths[i];
    responses[i].body_storage = std::span(room).subspan(i * 65536, 65536);
    responses[i].arena = &fields;
  }
  const bool whole = co_await client.exchange(requests, responses);
  std::println("one exchange of {} requests: {}", paths.size(), whole ? "done" : "failed");
  for (std::size_t i = 0; i < paths.size(); ++i) {
    const http2::client_response& r = responses[i];
    const std::string_view body(reinterpret_cast<const char*>(r.body_storage.data()),
                                std::min<std::size_t>(r.body_size, 24));
    std::println("  {}: {} {}, {} bytes{}, first: \"{}\"", paths[i], said(r.result), r.status,
                 r.body_size, r.truncated ? " (more than its room)" : "",
                 body.substr(0, body.find('\n')));
  }

  b.stop.request_cancel(); // the server says GOAWAY: no new streams
  fields.release();
  responses[0] = {};
  responses[0].body_storage = std::span(room).first(65536);
  responses[0].arena = &fields;
  const bool again =
      co_await client.exchange(std::span(requests).first(1), std::span(responses).first(1));
  std::println("after the server stopped: {}, {}", again ? "done" : "failed",
               said(responses[0].result));
  co_await client.close();
  done = true;
}
// guide: end

} // namespace

int main() {
  bench b;
  bool done = false;
  b.executor.spawn(ask(b, done));
  if (!b.run_until([&] { return done; })) {
    std::println("the test did not end");
    return 1;
  }
  if (!b.run_until([&] { return b.executor.stats().live_tasks == 0; })) {
    std::println("a connection did not end");
    return 1;
  }
  std::println("server: {} requests", b.stats.requests);
}
