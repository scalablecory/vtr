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
#include <type_traits>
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

// The requests of `/wait` are event streams that say nothing for a second, in which all the others
// are answered with a row each.
struct beside_events {
  exec::executor* ex = nullptr;
  task<void> stream(const http::request_head& head, auto&, auto& out) {
    if (head.target == "/wait") {
      (void)co_await out.flush();
      (void)co_await ex->sleep_for(time::seconds(1));
    } else {
      (void)co_await out.write(row);
    }
  }
};

// `rounds` times `at_once` requests on one connection.
template <class Client>
task<void> ask(Client& client, std::uint64_t rounds, std::size_t at_once, std::size_t size,
               bool& done) {
  constexpr std::size_t most = 100;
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

// The requests of `/wait` are event streams that say nothing for an hour.
struct beside_quiet {
  exec::executor* ex = nullptr;
  task<void> stream(const http::request_head& head, auto&, auto& out) {
    if (head.target == "/wait") {
      (void)co_await out.flush();
      (void)co_await ex->sleep_for(time::seconds(3600));
    } else {
      (void)co_await out.write(row);
    }
  }
};

// `count` requests one after the other, by the protocol alone: what this client does for one does
// not grow with the `Waiting` quiet event streams that it opens first.
template <std::uint32_t Waiting, class Stream>
task<void> ask_in_turn(Stream& stream, buffer_pool& buffers, std::uint64_t count, bool& done) {
  const http2::config config{.side = http2::role::client,
                             .initial_window_size = http2::max_window,
                             .connection_window = http2::max_window};
  http2::stats counts;
  http2::connection peer(config, counts);
  vtr::lease out = buffers.try_acquire(), in = buffers.try_acquire();
  std::uint32_t awaited = 0; // heads and ends still to come
  const auto ask = [&](std::string_view path) {
    const http::field request[] = {
        {":method", "GET"}, {":scheme", "http"}, {":path", path}, {":authority", "h"}};
    std::uint32_t id = 0;
    const auto written = peer.write_request({request, {}, {}}, true, out.spare(), id);
    if (!written)
      __builtin_trap();
    out.commit(static_cast<std::uint32_t>(*written));
  };
  out.commit(static_cast<std::uint32_t>(peer.write_control(out.spare())));
  std::uint32_t opened = 0;
  for (std::uint64_t asked = 0; opened < Waiting || asked < count || awaited != 0;) {
    if (awaited == 0) {
      if (opened < Waiting) {
        for (; opened < Waiting && awaited < 64; ++opened, ++awaited)
          ask("/wait");
      } else {
        ask("/");
        ++asked;
        awaited = 1;
      }
    }
    if (peer.wants_control())
      out.commit(static_cast<std::uint32_t>(peer.write_control(out.spare())));
    if (out.size() != 0) {
      auto sent = co_await io::write_all(stream, std::move(out));
      out = std::move(sent.buffer);
      out.clear();
    }
    auto got = co_await stream.read(std::move(in));
    if (!got.status || *got.status == 0)
      __builtin_trap();
    in = std::move(got.buffer);
    for (;;) {
      const http2::receive_result r = peer.receive(in.bytes());
      in.trim_front(static_cast<std::uint32_t>(r.consumed));
      if (r.ev.kind == http2::event_kind::none)
        break;
      if (r.ev.kind == http2::event_kind::data)
        peer.consume(r.ev.stream, r.ev.data.size());
      peer.release_fields();
      if (r.ev.stream != 0 && (r.ev.end_stream || opened < Waiting || asked == 0))
        --awaited;
    }
    if (in.size() == 0)
      in.clear();
  }
  stream.close();
  done = true;
}

// `rounds` times 200 requests one after the other, while the 99 before them are event streams: as
// the limit is a hundred, no two of the 200 are open at once.
constexpr std::size_t in_turn = 200;
template <class Client>
task<void> ask_beside_events(Client& client, std::uint64_t rounds, bool& done) {
  constexpr std::size_t events = 99, all = events + in_turn;
  static std::array<std::array<std::byte, 64>, all> bodies;
  static std::array<std::array<std::byte, 256>, all> rooms;
  std::array<http2::client_request, all> requests;
  for (std::size_t k = 0; k < all; ++k)
    requests[k] = {.method = "GET", .authority = "h", .path = k < events ? "/wait" : "/"};
  for (std::uint64_t i = 0; i < rounds; ++i) {
    std::array<http2::client_response, all> answers;
    std::array<std::optional<alloc::arena>, all> arenas;
    for (std::size_t k = 0; k < all; ++k) {
      arenas[k].emplace(rooms[k]);
      answers[k].body_storage = bodies[k];
      answers[k].arena = &*arenas[k];
    }
    (void)co_await client.exchange(requests, answers);
    for (std::size_t k = 0; k < all; ++k)
      if (answers[k].result != http2::outcome::complete ||
          answers[k].body_size != (k < events ? 0 : row.size()) ||
          (k < events) != (answers[k].order > in_turn))
        __builtin_trap();
  }
  co_await client.close();
  done = true;
}

template <class Handler, std::uint32_t Waiting = 0>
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
  constexpr bool events = std::is_same_v<Handler, beside_events>;
  constexpr bool in_turns = std::is_same_v<Handler, beside_quiet>;
  if constexpr (events || in_turns) {
    handler.ex = &ex;
    config.window_timeout = time::seconds(30); // as web-server has it
  }
  if constexpr (events)
    config.protocol.max_concurrent_streams = 100;
  auto [near, far] = sim::legacy::make_stream_pair(network);
  ex.spawn(http2::serve_connection(std::move(far), ex, buffers, answers, handler, config, stats,
                                   stop.token()));
  bool done = false;
  {
    http2::client client(near, ex, client_buffers, client_config, client_stats);
    if constexpr (in_turns)
      ex.spawn(ask_in_turn<Waiting>(near, client_buffers, rounds, done));
    else if constexpr (events)
      ex.spawn(ask_beside_events(client, rounds, done));
    else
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
BENCHMARK("http2: 64 streams of one row at once, as text", n) {
  serve<as_text<1>>(n, 64, row.size());
}
BENCHMARK("http2: a hundred streams of one row at once, as text", n) {
  serve<as_text<1>>(n, 100, row.size());
}
BENCHMARK("http2: 200 streams of one row in turn beside 99 that wait, as text", n) {
  serve<beside_events>(n, 1, row.size());
}
BENCHMARK("http2: a streamed answer of one row beside no other stream", n) {
  serve<beside_quiet, 0>(n, 1, 0);
}
BENCHMARK("http2: a streamed answer of one row beside 99 quiet streams", n) {
  serve<beside_quiet, 99>(n, 1, 0);
}
BENCHMARK("http2: a streamed answer of one row beside 9999 quiet streams", n) {
  serve<beside_quiet, 9999>(n, 1, 0);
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
