// One HTTP/1.1 connection over a keeping stream (vtr/io/testing/keeping_stream.hpp), whose other
// end the test plays by hand, with all that it takes its memory from: for what a connection's reads
// and writes leave behind (http_abandoned_read_test.cpp, http_kept_read_test.cpp).
#pragma once

#include "http_fixture.hpp"
#include <cstring>
#include <optional>
#include <string_view>
#include <vtr/io/testing/keeping_stream.hpp>
#include <vtr/testing/testing.hpp>

namespace {

using io::testing::keeping_stream;
using io::testing::keeping_wire;

// Begun by begin(), with `request` there already. A handler with a member `ex` gets the executor.
template <class Handler, std::size_t Buffers = 1, class Frames = frame_set>
struct one_connection {
  simulated_world world;
  fixed_buffer_pool<16384, Buffers> conn_pool;
  fixed_buffer_pool<4096, 2> resp_pool; // an answer on its way, and the next one
  http::server_config cfg;
  http::server_stats stats;
  alloc::arena_memory memory;
  Handler handler;
  Frames frames;
  io::cancel_source stop;
  keeping_wire on;
  std::optional<task<void>> serving;

  explicit one_connection(std::string_view request) {
    on.comes = request;
    if constexpr (requires { handler.ex; })
      handler.ex = &world.ex;
  }
  void begin() {
    serving.emplace(http::serve_connection(keeping_stream(on), world.ex, conn_pool, resp_pool,
                                           handler, cfg, stats, stop.token(), frames, memory));
    serving->handle().resume();
  }
  [[nodiscard]] bool ended() const { return serving->handle().done(); }
  // Lets time pass, and a read end that has a reason to, until the connection has ended.
  void run_for(duration limit) {
    const instant end = world.w.now() + limit;
    while (!ended() && world.w.now() < end) {
      (void)world.run_until([&] { return ended() || on.poll(); }, milliseconds(1));
      world.w.wait(std::min(end, world.w.now() + milliseconds(1)));
    }
  }
  // The task has gone with a read under way, whose memory the system writes on.
  void check_kept() {
    REQUIRE(!on.kept.empty());
    CHECK_EQ(conn_pool.in_use(), 1u); // no other connection's, while the system has it
    const auto room = on.kept.spare();
    std::memset(room.data(), 0xee, room.size()); // on linux-asan: it is memory still
    on.kept.reset();
    check_all_back();
  }
  void check_all_back() {
    CHECK_EQ(conn_pool.in_use(), 0u);
    CHECK_EQ(resp_pool.in_use(), 0u);
    CHECK_EQ(frames.in_use(), 0u);
  }
};

} // namespace
