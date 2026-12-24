// A pipelined_client that fails and is destroyed before a begin() it woke runs again.
//   turn_awaiter resume    the waiting begin() then runs: it reads the freed client
//   turn_awaiter destroy   the waiting task is destroyed instead: its awaiter does
//   turn_awaiter alive     the control: the client outlives the waiter
//
// From the repository root (2026-12-24, clang-20; the binary was started by hand):
//   tools/check.py build -p linux-asan http_pipeline_test
//   tools/probe.py research/http-turn-awaiter/turn_awaiter.cpp --cxx clang
//     --link http,simulation,arena,coro -p linux-asan
//     --flags="-fsanitize=address,undefined -fno-omit-frame-pointer -O1" -- resume
#include <coroutine>
#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <vtr/exec/executor.hpp>
#include <vtr/http/pipeline.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/testing/scripted_stream.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/sync/sync.hpp>

using namespace vtr;
using stream = io::legacy_stream<io::testing::scripted_stream<false, 32768>>;
using client = http::pipelined_client<stream, exec::executor, sync::wait_list>;

struct owner { // a task its holder may destroy while it waits
  struct promise_type : async_frame {
    owner get_return_object() { return {std::coroutine_handle<promise_type>::from_promise(*this)}; }
    std::suspend_never initial_suspend() noexcept { return {}; }
    std::suspend_always final_suspend() noexcept { return {}; }
    void return_void() {}
    void unhandled_exception() { std::terminate(); }
  };
  std::coroutine_handle<promise_type> frame;
};

// Sends one request. When the connection has failed and no request is left, lets the client go.
task<void> first(std::unique_ptr<client>& c, sync::event& gate, bool keep) {
  {
    auto r = co_await c->begin("GET", "/a", "h");
    (void)co_await gate.wait();
    const bool sent = co_await r->finish(); // fails: no buffer
    std::printf("first: sent %d, broken %d\n", sent, c->broken());
  }
  if (!keep)
    c.reset(); // its request is gone; the second task has none yet
}
owner second(client& c) {
  auto r = co_await c.begin("GET", "/b", "h"); // waits for its turn
  std::printf("second: %s\n", r ? "a request" : "refused");
}

int main(int argc, char** argv) {
  const char* how = argc > 1 ? argv[1] : "resume";
  sim::world world;
  sim::virtual_clock clock(world);
  exec::executor ex{time::clock_ref(clock)};
  fixed_buffer_pool<4096, 1> pool;
  const lease held = pool.try_acquire(); // so finish() has no buffer, and the client fails
  http::pipeline_config cfg;
  http::pipeline_stats stats;
  stream s;
  auto c = std::make_unique<client>(s, ex, ex, pool, cfg, stats);
  sync::event gate(ex);
  ex.spawn(first(c, gate, std::strcmp(how, "alive") == 0));
  while (ex.run_ready(1) > 0) {
  }
  const owner waiting = second(*c);
  gate.set();
  while (c != nullptr && ex.run_ready(1) > 0) {
  } // one step at a time: stops once the client is gone
  if (std::strcmp(how, "destroy") == 0) {
    waiting.frame.destroy();
    std::puts("second: destroyed");
    while (ex.run_ready(1) > 0) {
    }
    return 0;
  }
  while (ex.run_ready(1) > 0) {
  }
  waiting.frame.destroy();
}
