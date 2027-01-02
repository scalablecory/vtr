// Two ends of a loopback TCP connection that receive through one buffer ring
// (vtr/uring/receive.hpp), driven by the ring alone, as the receive contract's fixture wants it
// (vtr/io/testing/receive_contract.hpp).
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <optional>
#include <sys/socket.h>
#include <utility>
#include <vector>
#include <vtr/allocators/limited.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/received_pieces.hpp>
#include <vtr/io/testing/receive_contract.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/receive.hpp>

namespace receive_tests {

inline constexpr vtr::io::ipv4_address loopback = vtr::io::ipv4_address::from_octets(127, 0, 0, 1);

// The ring's page source, which counts what is out: joined blocks come from it.
struct counted_pages {
  std::size_t out = 0;
  static void* take(void* ctx, std::size_t bytes) noexcept {
    static_cast<counted_pages*>(ctx)->out += bytes;
    return vtr::alloc::pages::allocate(bytes);
  }
  static void give(void* ctx, void* memory, std::size_t bytes) noexcept {
    static_cast<counted_pages*>(ctx)->out -= bytes;
    vtr::alloc::pages::deallocate(memory, bytes);
  }
};

struct options {
  std::uint32_t buffer = 2048;
  std::size_t buffer_bytes = SIZE_MAX; // what the receive buffers' pool may take
  std::uint32_t spare = 2;
  std::uint32_t most_unread = 64 * 1024;
  int socket_buffers = 32 * 1024; // the kernel's: a sender stands soon; 0: as it makes them
  bool kernel_bounds = true;      // false: as if it took no receive for many arrivals
};

struct receive_fixture {
  // With the old read beside the contract: io::write_all wants a byte_stream.
  using Stream = vtr::io::read_by_lease<vtr::uring::tcp_receive_stream>;
  using stream_type = Stream;
  using memory = vtr::alloc::limited<vtr::alloc::pages>;
  using clock = vtr::uring::monotonic_clock;
  static constexpr vtr::time::duration settles = vtr::time::milliseconds(20);

  struct sleeper {
    vtr::time::instant until;
    std::coroutine_handle<> who;
  };

  options set;
  counted_pages pages;
  vtr::uring::ring ring{{&pages, &counted_pages::take, &counted_pages::give}};
  memory room{set.buffer_bytes};
  vtr::paged_buffer_pool<vtr::alloc::allocator_ref<memory>> receives{set.buffer, room};
  vtr::paged_buffer_pool<> sends{4096};
  std::optional<vtr::uring::receive_buffers> buffers;
  std::vector<sleeper> sleepers;
  std::size_t pages_before = 0; // the ring's own

  explicit receive_fixture(options with = {}) : set(with) {
    VTR_ASSERT(ring.init().has_value());
    buffers.emplace(ring, receives,
                    vtr::uring::buffer_ring_config{
                        .spare = set.spare, .headroom = vtr::io::received_pieces::head_size});
    if (!set.kernel_bounds)
      buffers->kernel_refused_bound();
  }

  // Runs the ring and the sleepers until `done`, at most `limit`.
  template <class Done>
  bool pump(Done done, vtr::time::duration limit = vtr::time::seconds(8)) {
    const auto end = clock{}.now() + limit;
    while (!done()) {
      const auto now = clock{}.now();
      if (now > end)
        return false;
      auto next = now + vtr::time::milliseconds(10);
      for (std::size_t i = 0; i < sleepers.size();) {
        const sleeper one = sleepers[i];
        if (one.until > now) {
          next = std::min(next, one.until);
          ++i;
          continue;
        }
        sleepers.erase(sleepers.begin() + static_cast<std::ptrdiff_t>(i));
        one.who.resume();
        next = now;
      }
      if (next == now)
        ring.poll();
      else
        ring.wait(next);
    }
    return true;
  }
  bool run(vtr::task<void> body) {
    struct hook : vtr::detached_hook {
      bool done = false;
    } ended;
    ended.on_done = [](vtr::detached_hook* h) noexcept { static_cast<hook*>(h)->done = true; };
    vtr::start_detached(std::move(body), &ended);
    return pump([&] { return ended.done; });
  }

  struct pause_awaiter {
    receive_fixture& in;
    vtr::time::instant until;
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> who) { in.sleepers.push_back({until, who}); }
    void await_resume() const noexcept {}
  };
  vtr::task<void> pause(vtr::time::duration how_long) {
    co_await pause_awaiter{*this, clock{}.now() + how_long};
  }

  vtr::task<void> accepts(vtr::uring::tcp_listener& listener, vtr::uring::tcp_stream& out) {
    auto stream = co_await listener.accept();
    VTR_ASSERT(stream.has_value());
    out = std::move(*stream);
  }
  vtr::task<void> connects(vtr::io::ipv4_endpoint to, vtr::uring::tcp_stream& out) {
    auto stream = co_await vtr::uring::connect(ring, to);
    VTR_ASSERT(stream.has_value());
    out = std::move(*stream);
  }
  vtr::task<std::pair<vtr::uring::tcp_stream, vtr::uring::tcp_stream>> sockets() {
    auto listener = vtr::uring::tcp_listener::listen(ring, {loopback, 0});
    vtr::uring::tcp_stream a, b;
    co_await vtr::when_all(accepts(listener, b), connects(listener.local_endpoint(), a));
    constexpr int on = 1;
    for (const int fd : {a.fd(), b.fd()}) {
      VTR_ASSERT(::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on) == 0);
      for (const int which : {SO_SNDBUF, SO_RCVBUF})
        VTR_ASSERT(set.socket_buffers == 0 ||
                   ::setsockopt(fd, SOL_SOCKET, which, &set.socket_buffers,
                                sizeof set.socket_buffers) == 0);
    }
    co_return std::pair{std::move(a), std::move(b)};
  }
  Stream receiving(vtr::uring::tcp_stream socket) {
    return Stream(vtr::uring::tcp_receive_stream(std::move(socket), *buffers, set.most_unread));
  }
  vtr::task<std::pair<Stream, Stream>> connect() {
    auto [a, b] = co_await sockets();
    std::pair both{receiving(std::move(a)), receiving(std::move(b))};
    pages_before = pages.out;
    co_return both;
  }

  vtr::lease buffer() { return sends.try_acquire(); }
  std::size_t most_unread() const noexcept { return set.most_unread; }
  std::size_t held() const noexcept {
    return std::size_t{buffers->stats().out} * set.buffer + (pages.out - pages_before);
  }
  std::size_t buffers_free() const noexcept { return 1000 - sends.in_use(); }
};

} // namespace receive_tests
