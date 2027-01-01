// One event to a hundred listeners over io_uring, each on an HTTP/1.1 connection of its own: the
// events leave in a few system calls, whose number the ring counts.
#include <array>
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>
#include <vtr/arena/arena.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http/server.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/net.hpp>
#include <vtr/web/events.hpp>
#include <vtr/web/router.hpp>
#include <vtr/web/routes.hpp>

using namespace vtr;

namespace {

constexpr std::size_t listeners = 100;

struct news {
  uring::ring* ring = nullptr;
  exec::executor* loop = nullptr;
  time::instant opens{}; // when each is told, all in one turn
  std::size_t woken = 0, told = 0;
  // The ring's system calls: at the start, for the heads and for the events.
  std::uint64_t before = 0, heads = 0, calls = 0;
};
task<void> tells(web::event_writer& events, news& of) {
  if (!co_await of.loop->sleep_until(of.opens, events.stop()))
    co_return;
  if (of.woken == 0)
    of.heads = of.ring->stats().enters - of.before;
  const web::server_event on{.data = "on"};
  task<bool> sends = ++of.woken % 2 == 0 ? events.send(on) : events.send({&on, 1});
  const bool sent = co_await std::move(sends);
  of.told += sent ? 1 : 0;
  of.calls = of.ring->stats().enters - of.before - of.heads;
  (void)co_await of.loop->sleep_for(time::seconds(30), events.stop());
}
using router = web::router<web::routes<web::events<"/news", tells>>, news>;

struct server {
  server() {
    REQUIRE(ring.init().has_value());
    of.ring = &ring;
    of.loop = &loop;
  }
  uring::ring ring;
  uring::monotonic_clock clock;
  exec::executor loop{time::clock_ref(clock)};
  paged_buffer_pool<> requests{4096}, answers{4096};
  http::server_config config;
  http::server_stats stats;
  news of;
  router handler{of};
};

task<void> serve_one(server& on, uring::tcp_stream stream) {
  alloc::default_pool frames;
  alloc::arena_memory memory;
  http::connection<uring::tcp_stream, exec::executor, router, alloc::default_pool> one(
      stream, on.loop, on.requests, on.answers, on.handler, on.config, on.stats, frames, memory);
  try {
    co_await one.run({});
  } catch (const failure&) { // the listener has closed
  }
}

task<void> listen(server& on, std::size_t& heard) {
  std::array<int, listeners> peers{};
  constexpr std::string_view text = "GET /news HTTP/1.1\r\nHost: a\r\n\r\n";
  on.of.opens = on.loop.now() + time::milliseconds(200);
  on.of.before = on.ring.stats().enters;
  for (int& peer : peers) {
    std::array<int, 2> ends{};
    REQUIRE(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends.data()) == 0);
    peer = ends[1];
    on.loop.spawn(serve_one(on, uring::tcp_stream(on.ring, ends[0])));
    REQUIRE(::write(peer, text.data(), text.size()) == static_cast<ssize_t>(text.size()));
  }
  for (int i = 0; i < 1000 && on.of.told != listeners; ++i)
    (void)co_await on.loop.sleep_for(time::milliseconds(10));
  for (const int peer : peers) {
    std::array<char, 4096> in{};
    const auto got = ::recv(peer, in.data(), in.size(), MSG_DONTWAIT);
    if (got > 0 && std::string_view(in.data(), static_cast<std::size_t>(got))
                       .ends_with("\r\n\r\n9\r\ndata:on\n\n\r\n"))
      ++heard;
    ::close(peer);
  }
  for (int i = 0; i < 1000 && on.loop.stats().live_tasks > 1; ++i)
    (void)co_await on.loop.sleep_for(time::milliseconds(10));
}

} // namespace

TEST_CASE("web events: one event to a hundred listeners leaves in a few system calls") {
  server on;
  std::size_t heard = 0;
  exec::run(on.loop, listen(on, heard), on.ring);
  CHECK_EQ(on.of.woken, listeners);
  CHECK_EQ(on.of.told, listeners);
  CHECK_EQ(heard, listeners);
  std::printf("  heads: %llu system calls, events: %llu\n",
              static_cast<unsigned long long>(on.of.heads),
              static_cast<unsigned long long>(on.of.calls));
  CHECK(on.of.heads < listeners / 2); // `listen` looks every 10 ms, about 20 times
  CHECK(on.of.calls < 10);
}
