// A test of word_counter.hpp's handler without a network or a real clock: the server reads
// from a simulated connection on virtual time, so a client that waits 30 s takes no time.
#include "word_counter.hpp"
#include <cstdio>
#include <cstring>
#include <print>
#include <string>
#include <string_view>
#include <vtr/exec/executor.hpp>
#include <vtr/http/server.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>

namespace {

// guide: world
// A simulated network and clock, the server's memory and settings, and the handler.
struct bench {
  vtr::sim::world world;
  vtr::sim::io_backend network{world};
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> requests{16384};
  vtr::paged_buffer_pool<> answers{4096};
  vtr::paged_buffer_pool<> client_buffers{4096};
  vtr::http::server_config config;
  vtr::http::server_stats stats;
  word_counter counter;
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

// Sends `request` to a fresh connection of the server, `piece` bytes at a time (at most a
// client buffer's 4096), then stops sending if `hang_up`, and gives what comes back until
// the server closes or 60 s of virtual time have passed.
vtr::task<void> talk(bench& b, std::string_view request, std::size_t piece, std::string& reply,
                     bool hang_up = false) {
  auto [client, server] = vtr::sim::legacy::make_stream_pair(b.network);
  b.executor.spawn(vtr::http::serve_connection(std::move(server), b.executor, b.requests, b.answers,
                                               b.counter, b.config, b.stats, b.stop.token()));
  for (std::size_t at = 0; at < request.size(); at += piece) {
    const std::string_view part = request.substr(at, piece);
    vtr::lease buffer = b.client_buffers.try_acquire();
    if (!buffer || part.size() > buffer.capacity()) {
      reply = "the test's client has no buffer for it";
      co_return;
    }
    std::memcpy(buffer.append(static_cast<std::uint32_t>(part.size())).data(), part.data(),
                part.size());
    const auto sent = co_await vtr::io::write_all(client, std::move(buffer));
    if (!sent.status) {
      reply = "the server stopped reading";
      co_return;
    }
  }
  if (hang_up)
    client.shutdown_write();
  vtr::io::cancel_source give_up;
  const vtr::time::instant end = b.executor.now() + vtr::time::seconds(60);
  vtr::exec::executor::deadline limit(b.executor, give_up, end);
  for (;;) {
    auto got = co_await client.read(b.client_buffers.try_acquire(), give_up.token());
    if (!got.status || *got.status == 0)
      break;
    reply.append(reinterpret_cast<const char*>(got.buffer.bytes().data()), got.buffer.size());
  }
}
// guide: end

// The status line and the body of `reply`.
void show(std::string_view what, const std::string& reply) {
  const std::size_t line_end = reply.find("\r\n");
  const std::size_t body = reply.find("\r\n\r\n");
  std::println("{}", what);
  std::println("  {}", std::string_view(reply).substr(0, line_end));
  if (body != std::string::npos && body + 4 < reply.size())
    std::print("  {}", std::string_view(reply).substr(body + 4));
}

vtr::task<void> all(bench& b) {
  // guide: cases
  std::string reply;
  co_await talk(b,
                "POST /count HTTP/1.1\r\nHost: x\r\nConnection: close\r\nContent-Length: 20\r\n\r\n"
                "one two\nthree\n four\n",
                3, reply); // three bytes at a time: cut everywhere
  show("a text in pieces of 3 bytes", reply);

  reply.clear();
  const vtr::time::instant asked = b.executor.now();
  co_await talk(b, "POST /count HTTP/1.1\r\nHost: x\r\nContent-Length: 100\r\n\r\nhalf", 1000,
                reply);
  show("4 of 100 bytes, then nothing", reply);
  std::println("  after {} s of virtual time", (b.executor.now() - asked).ns / 1'000'000'000);

  reply.clear();
  co_await talk(b, "POST /count HTTP/1.1\r\nHost: x\r\nContent-Length: 100\r\n\r\nhalf", 1000,
                reply, true);
  show("4 of 100 bytes, then the client stops sending", reply);

  reply.clear();
  const std::string big(70'000, 'x'); // over the 64 KiB the settings let in
  co_await talk(b, "POST /count HTTP/1.1\r\nHost: x\r\nContent-Length: 70000\r\n\r\n" + big, 4096,
                reply);
  show("a text of 70000 bytes", reply);

  reply.clear();
  co_await talk(b,
                "POST /count HTTP/1.1\r\nHost: x\r\nContent-Length: 3\r\n"
                "Transfer-Encoding: chunked\r\n\r\n0\r\n\r\n",
                1000, reply); // two lengths: a smuggling attempt
  show("a length and chunks at once", reply);
  // guide: end
}

vtr::task<void> run_all(bench& b, bool& done) {
  co_await all(b);
  done = true;
}

} // namespace

int main() {
  bench b; // settings as the server's own: 64 KiB of body, 30 s for it
  bool done = false;
  b.executor.spawn(run_all(b, done));
  if (!b.run_until([&] { return done; })) {
    std::println("the test did not end");
    return 1;
  }
  b.stop.request_cancel(); // and the connections end before what they use goes
  if (!b.run_until([&] { return b.executor.stats().live_tasks == 0; })) {
    std::println("a connection did not end");
    return 1;
  }
  std::println("requests {}, bad {}, timeouts {}", b.stats.requests, b.stats.bad_requests,
               b.stats.timeouts);
}
