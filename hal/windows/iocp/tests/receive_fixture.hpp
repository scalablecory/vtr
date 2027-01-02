// Two ends of a loopback TCP connection that receive through one pool (vtr/iocp/receive.hpp),
// driven by the port alone, as the receive contract's fixture wants it
// (vtr/io/testing/receive_contract.hpp).
#pragma once

#include "fixtures.hpp"

#include <algorithm>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/allocators/limited.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/io/received_pieces.hpp>
#include <vtr/io/testing/receive_contract.hpp>
#include <vtr/iocp/receive.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace vtr::iocp::testing {

// iocp_native_helpers.cpp: what a socket that doesn't wait takes of `bytes` now; 0 when nothing.
// TCP_NODELAY on.
std::size_t send_now(native_socket socket, std::span<const std::byte> bytes);
void no_delay(native_socket socket);

// The port's page source, which counts what is out: joined blocks come from it.
struct counted_pages {
  std::size_t out = 0;
  static void* take(void* ctx, std::size_t bytes) noexcept {
    static_cast<counted_pages*>(ctx)->out += bytes;
    return alloc::pages::allocate(bytes);
  }
  static void give(void* ctx, void* memory, std::size_t bytes) noexcept {
    static_cast<counted_pages*>(ctx)->out -= bytes;
    alloc::pages::deallocate(memory, bytes);
  }
};

struct receive_options {
  std::uint32_t buffer = 2048;
  std::size_t buffer_bytes = SIZE_MAX; // what the receive buffers' pool may take
  std::uint32_t most_unread = 64 * 1024;
  int socket_buffers = 32 * 1024; // Windows': a sender stands soon; 0: as it makes them
};

template <class E>
struct receive_fixture {
  // With the old read beside the contract: io::write_all wants a byte_stream.
  using stream_type = io::read_by_lease<basic_tcp_receive_stream<E>>;
  using memory = alloc::limited<alloc::pages>;
  static constexpr time::duration settles = time::milliseconds(20);
  static constexpr bool drops_at_a_reset = true;

  struct sleeper {
    time::instant until;
    std::coroutine_handle<> who;
  };

  receive_options set;
  counted_pages pages;
  port events{{&pages, &counted_pages::take, &counted_pages::give}};
  memory room{set.buffer_bytes};
  paged_buffer_pool<alloc::allocator_ref<memory>> receives{set.buffer, room};
  paged_buffer_pool<> sends{4096};
  std::optional<receive_buffers> buffers{std::in_place, events, receives};
  std::vector<sleeper> sleepers;
  std::size_t pages_before = 0; // the port's own

  explicit receive_fixture(receive_options with = {}) : set(with) {}

  // Runs the port and the sleepers until `done`, at most `limit`.
  template <class Done>
  bool pump(Done done, time::duration limit = time::seconds(8)) {
    const auto end = monotonic_clock{}.now() + limit;
    while (!done()) {
      const auto now = monotonic_clock{}.now();
      if (now > end)
        return false;
      auto next = now + time::milliseconds(10);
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
        events.poll();
      else
        events.wait(next);
    }
    return true;
  }
  void passes(time::duration how_long) {
    const auto until = monotonic_clock{}.now() + how_long;
    (void)pump([&] { return monotonic_clock{}.now() >= until; });
  }
  bool run(task<void> body) {
    struct hook : detached_hook {
      bool done = false;
    } ended;
    ended.on_done = [](detached_hook* h) noexcept { static_cast<hook*>(h)->done = true; };
    start_detached(std::move(body), &ended);
    return pump([&] { return ended.done; });
  }

  struct pause_awaiter {
    receive_fixture& in;
    time::instant until;
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> who) { in.sleepers.push_back({until, who}); }
    void await_resume() const noexcept {}
  };
  task<void> pause(time::duration how_long) {
    co_await pause_awaiter{*this, monotonic_clock{}.now() + how_long};
  }

  task<std::pair<basic_tcp_stream<E>, basic_tcp_stream<E>>> sockets() {
    auto both = co_await connected_pair<E>(events);
    for (const native_socket socket : {both.first.socket(), both.second.socket()}) {
      no_delay(socket);
      if (set.socket_buffers != 0)
        set_buffers(socket, set.socket_buffers);
    }
    co_return both;
  }
  stream_type receiving(basic_tcp_stream<E> socket) {
    return stream_type(basic_tcp_receive_stream<E>(std::move(socket), *buffers, set.most_unread));
  }
  task<std::pair<stream_type, stream_type>> connect() {
    auto [a, b] = co_await sockets();
    std::pair both{receiving(std::move(a)), receiving(std::move(b))};
    pages_before = pages.out;
    co_return both;
  }

  lease buffer() { return sends.try_acquire(); }
  std::size_t most_unread() const noexcept { return set.most_unread; }
  std::size_t held() const noexcept {
    return receives.in_use() * set.buffer + (pages.out - pages_before);
  }
  std::size_t buffers_free() const noexcept { return 1000 - sends.in_use(); }
};

} // namespace vtr::iocp::testing
