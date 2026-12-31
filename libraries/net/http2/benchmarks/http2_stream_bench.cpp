// A streaming handler's small answers over HTTP/2, written as text or into a room
// (vtr/http/room.hpp): the server whole, asked by this library's client over a simulated
// connection. An operation has the client's and the simulation's work in it too, the same in every
// case of one shape, so what a case says is its difference to its neighbor, or to the same case
// before a change (tools/perf/insn.py).
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/bench/bench.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http2/client.hpp>
#include <vtr/http2/server.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;

namespace {

constexpr std::string_view row = "a row of thirty-two characters.\n";

// Answers with `Rows` rows, each a write of its own.
template <int Rows>
struct as_text {
  task<void> stream(const http::request_head&, auto&, auto& out) {
    for (int i = 0; i < Rows; ++i)
      (void)co_await out.write(row);
  }
};
template <int Rows>
struct in_a_room {
  task<void> stream(const http::request_head&, auto&, http::room_stream auto& out) {
    http::room room = co_await out.send_room();
    for (int i = 0; room && i < Rows; ++i) {
      http::slice piece = room.slice(0, row.size());
      std::memcpy(piece.bytes().data(), row.data(), row.size());
      out.write(std::move(piece));
      room.consume(row.size());
    }
  }
};

// `rounds` times `at_once` requests on one connection.
template <class Client>
task<void> ask(Client& client, std::uint64_t rounds, std::size_t at_once, std::size_t size,
               bool& done) {
  constexpr std::size_t most = 8;
  static std::array<std::array<std::byte, 1024>, most> bodies;
  static std::array<std::array<std::byte, 1024>, most> rooms;
  const http2::client_request one{.method = "GET", .authority = "h", .path = "/"};
  std::array<http2::client_request, most> requests;
  requests.fill(one);
  for (std::uint64_t i = 0; i < rounds; ++i) {
    std::array<http2::client_response, most> answers;
    std::array<std::optional<alloc::arena>, most> arenas;
    for (std::size_t k = 0; k < at_once; ++k) {
      arenas[k].emplace(rooms[k]);
      answers[k].body_storage = bodies[k];
      answers[k].arena = &*arenas[k];
    }
    (void)co_await client.exchange({requests.data(), at_once}, {answers.data(), at_once});
    for (std::size_t k = 0; k < at_once; ++k)
      if (answers[k].result != http2::outcome::complete || answers[k].body_size != size)
        __builtin_trap();
  }
  co_await client.close();
  done = true;
}

template <class Handler>
void serve(std::uint64_t rounds, std::size_t at_once, std::size_t size) {
  sim::world world;
  sim::io_backend network(world);
  sim::virtual_clock clock(world);
  exec::executor ex{time::clock_ref(clock)};
  paged_buffer_pool<> buffers{16384}, client_buffers{16384 + 9}, answers{4096};
  http2::server_config config;
  http2::server_stats stats;
  http2::client_config client_config;
  http2::client_stats client_stats;
  io::cancel_source stop;
  Handler handler;
  auto [near, far] = sim::legacy::make_stream_pair(network);
  ex.spawn(http2::serve_connection(std::move(far), ex, buffers, answers, handler, config, stats,
                                   stop.token()));
  bool done = false;
  {
    http2::client client(near, ex, client_buffers, client_config, client_stats);
    ex.spawn(ask(client, rounds, at_once, size, done));
    while (!done || ex.stats().live_tasks != 0) {
      bool moved = ex.fire_timers() > 0;
      moved |= ex.run_ready(64) > 0;
      moved |= world.poll();
      if (moved)
        continue;
      const time::instant next = std::min(ex.next_timer(), world.next_event());
      if (next == time::instant::max())
        __builtin_trap();
      world.wait(next);
    }
  }
}

} // namespace

BENCHMARK("http2: a streamed answer of one row, as text", n) {
  serve<as_text<1>>(n, 1, row.size());
}
BENCHMARK("http2: a streamed answer of ten rows, as text", n) {
  serve<as_text<10>>(n, 1, 10 * row.size());
}
BENCHMARK("http2: eight streams of ten rows at once, as text", n) {
  serve<as_text<10>>(n, 8, 10 * row.size());
}
BENCHMARK("http2: a streamed answer of one row, in a room", n) {
  serve<in_a_room<1>>(n, 1, row.size());
}
BENCHMARK("http2: a streamed answer of ten rows, in a room", n) {
  serve<in_a_room<10>>(n, 1, 10 * row.size());
}
BENCHMARK("http2: eight streams of ten rows at once, in a room", n) {
  serve<in_a_room<10>>(n, 8, 10 * row.size());
}

VTR_BENCH_MAIN
