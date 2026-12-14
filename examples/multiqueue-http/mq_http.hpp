// The multiqueue-http composition's per-core code, shared by the bootable image (uefi.cpp:
// one core per virtio-net queue pair) and its simulated twin (sim.cpp: one executor per
// core in one thread, frames put on random queues). Every core runs its own net::stack
// with the same MAC and address over its own pair; net::steered_receive_loop hands each
// frame a core does not own to its owner (vtr/net/steering.hpp) through that core's inbox,
// a bounded multi-producer ring with a doorbell, and the owner feeds it to its stack.
//
// A `Bell` has ring() (from any core) and wait(token) (an awaitable, used only by the core
// that owns the bell; it may return early, and it ends when the token is canceled).
#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/http/server.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net/steering.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sync/rings.hpp>

namespace mq_http {

inline constexpr std::uint16_t http_port = 80;
inline constexpr std::uint16_t report_port = 7000; // the host's: each core says who it is
inline constexpr std::uint16_t stop_port = 9;      // a datagram here stops every core
inline constexpr std::size_t max_frame = 1514;     // no receive coalescing (GUEST_TSO)

// HTTP connections each core serves at once. The flow hash spreads a peer's connections
// over the cores unevenly, so one core may get more than its share; each connection over
// its limit is answered 503 (Retry-After: 1) and, up to `lingering_rejections` at once,
// closed gracefully: FIN, then its request drained. A close with the request unread would
// be a reset (RFC 9293 3.10.4) that the client may report instead of the 503, as
// mq_http_uefi_more_pairs did one run in six: two cores of 16 against the test's 32
// fetches at once. Each lingering rejection holds a timer and a stack connection slot
// for up to reject_timeout + linger, and the 503 a response buffer: the pool has one per
// served connection and one per lingering rejection (with only the former, a burst that
// keeps every served connection writing finds none for the 503, and the connection is
// closed without it: a reset, seen in mq_http_sim).
inline constexpr unsigned http_connections = 16;
inline constexpr unsigned lingering_rejections = 16;
inline constexpr unsigned response_buffers = http_connections + lingering_rejections;

inline vtr::http::server_config server_config() noexcept {
  vtr::http::server_config c;
  c.lingering_rejections = lingering_rejections;
  return c;
}

// A frame on its way to its owner: copied, since a lease stays on its core (decision 0029).
struct handed_frame {
  std::uint16_t length = 0;
  bool l4_checksum_ok = false;
  std::byte bytes[max_frame];
};

// One core's cross-core state and counts. The inbox takes frames from every other core.
// What the other cores write (the wake flag, inbox_full) has its own cache line, apart
// from the owner's counters, so a producer's doorbell check does not contend with the
// owner's counting (review P9D-13).
template <class Bell>
struct core_state {
  std::uint16_t index = 0;
  vtr::sync::mpsc_ring<handed_frame, 64> inbox;
  alignas(vtr::sync::cache_line) vtr::sync::wake_flag<> flag;
  // Written by other cores: frames their inbox push found no room for (or too long).
  std::atomic<std::uint64_t> inbox_full{0};
  Bell bell;
  // This core's.
  alignas(vtr::sync::cache_line) vtr::net::steering_stats steering;
  std::uint64_t served = 0, handed_in = 0, no_buffer = 0, bell_waits = 0;
  bool reported = false;
};

// steered_receive_loop's `forward`: into the owner's inbox, ringing it if it sleeps. A full
// inbox drops the frame (counted on the owner): loss, which TCP repairs, never a wait. The
// frame is written once, into its inbox cell, and only its own length (review P9D-13).
template <class Cores>
struct to_inbox {
  Cores* cores;
  void operator()(std::uint16_t core, std::span<const std::byte> frame,
                  bool l4_checksum_ok) const noexcept {
    auto& c = *(*cores)[core];
    if (frame.size() > max_frame) { // a host MTU above 1500 (review P9D-8)
      c.inbox_full.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    const bool pushed = c.inbox.try_push_with([&](handed_frame& f) noexcept {
      f.length = static_cast<std::uint16_t>(frame.size());
      f.l4_checksum_ok = l4_checksum_ok;
      std::memcpy(f.bytes, frame.data(), frame.size());
    });
    if (!pushed) {
      c.inbox_full.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    if (c.flag.should_ring())
      c.bell.ring();
  }
};

inline constexpr std::size_t inbox_batch = 16;

// The owner's side: frames from the inbox into this core's stack, each copied into a
// receive buffer of this core's pool (none free: dropped and counted). Sleeps on the bell
// when the inbox is empty (the wake_flag handshake: a push after prepare_sleep rings).
// After each batch it yields to the executor, so other cores that keep the inbox full
// cannot starve this core's own receive loop, server and timers (review P9R-7). `Stack`
// is net::stack (a test's stand-in takes input() the same way).
template <class Stack, class Executor, class Core>
vtr::task<void> inbox_loop(Stack& st, Executor& ex, vtr::buffer_pool& rx, Core& c,
                           vtr::io::cancel_token t) {
  while (!t.requested()) {
    auto take = [&](handed_frame&& f) noexcept {
      vtr::lease l = rx.try_acquire();
      if (l.empty()) {
        ++c.no_buffer;
        return;
      }
      l.clear();
      std::memcpy(l.append(f.length).data(), f.bytes, f.length);
      ++c.handed_in;
      st.input(std::move(l), f.l4_checksum_ok);
    };
    if (c.inbox.drain(take, inbox_batch) != 0) {
      co_await ex.yield(); // more may wait: others run first
      continue;
    }
    c.flag.prepare_sleep();
    if (c.inbox.empty()) {
      ++c.bell_waits;
      co_await c.bell.wait(t);
    }
    c.flag.awake();
  }
}

// The page: which core answered.
struct hello {
  std::uint64_t* served;
  std::uint16_t core;
  void operator()(const vtr::http::request&, vtr::http::response& rs) {
    ++*served;
    char text[] = "hello from core 0\n";
    text[16] = static_cast<char>('0' + core % 10);
    rs.write(std::string_view(text, sizeof text - 1));
  }
};

// The core's own connection out: to the host's report port, saying its index, so the
// test sees a flow this core opened come back to it (its ephemeral port's share). Tries
// for about 10 s (the host may not listen yet); `*ok` when the byte is acknowledged and
// the host closed.
template <class Timers>
vtr::task<void> report_in(vtr::net::stack& st, Timers& ex, vtr::buffer_pool& pool,
                          vtr::io::ipv4_endpoint to, std::uint16_t index, bool* ok,
                          vtr::io::cancel_token t) {
  for (int attempt = 0; attempt < 50 && !t.requested(); ++attempt) {
    if (attempt > 0 && !co_await ex.sleep_for(vtr::time::milliseconds(200), t))
      co_return;
    auto s = co_await vtr::net::legacy::tcp_connect(st, to);
    if (!s)
      continue;
    auto l = pool.try_acquire();
    if (l.empty()) {
      s->close();
      continue;
    }
    l.clear();
    l.append(1)[0] = std::byte{static_cast<unsigned char>('0' + index % 10)};
    auto w = co_await vtr::io::write_all(*s, std::move(l));
    bool closed = false;
    if (w.status) { // the host closes after reading it
      auto r = co_await s->read(pool.try_acquire());
      closed = r.status && *r.status == 0;
    }
    s->close();
    if (closed) {
      *ok = true;
      co_return;
    }
  }
}

} // namespace mq_http
