// What a TCP operation waits on (decision 0244 amendment A4), for a program that shows it: a
// connect waits for the SYN-ACK until the SYN's retransmission timer; a write that found no
// room in the send ring waits for the peer's window (window 0, until the next zero-window
// probe) or for acknowledgments (until the retransmission timer). The values come from tcp's
// connection (send_window, retransmit_deadline, persist_deadline); tcp itself takes no watch.
//
// A watch (`tcp_watch`) goes to the overloads that take one (tcp_stream::write,
// tcp6_stream::write, stack::tcp_connect), which wrap the plain awaiter in watched_awaiter:
// `waiting(wait)` once when the operation suspends, `waited()` once when it resumes. The
// watch is kept in the awaiter alone, by pointer, and must outlive the await. A program that
// calls the plain overloads compiles to what it would without this header.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/time/time.hpp>

namespace vtr::net {

// What a waiting TCP operation waits for, as plain values.
struct tcp_wait {
  // What the operation waits for.
  enum class on : std::uint8_t { syn_ack, peer_window, acknowledgment };
  on what = on::syn_ack;
  std::size_t queued = 0;   // bytes written and not yet acknowledged
  std::uint32_t window = 0; // the peer's send window, in bytes
  // The deadline of the timer armed for it (the retransmission or persist timer), on the
  // stack's clock; time::instant::max() when none is armed.
  time::instant until = time::instant::max();
};

// What follows a TCP operation's wait: told once when it starts and once when the coroutine
// resumes, on the awaiting coroutine's core. A coroutine destroyed while it waits is told no
// `waited`: its frame, which may hold the watch, is going. Neither may throw, resume a
// coroutine or close the stream.
template <class W>
concept tcp_watch = requires(W& watch, const tcp_wait& wait) {
  { watch.waiting(wait) } noexcept;
  { watch.waited() } noexcept;
};

// `Awaiter` (a stream's write or a connect, which offer wait_now()) with a watch told of its
// wait. The awaiter is built in place: neither is copied nor moved.
template <class Awaiter, tcp_watch W>
class watched_awaiter {
public:
  template <class... A>
  explicit watched_awaiter(W& watch, A&&... args) noexcept
      : inner_(std::forward<A>(args)...), watch_(&watch) {}
  watched_awaiter(const watched_awaiter&) = delete;
  watched_awaiter& operator=(const watched_awaiter&) = delete;

  bool await_ready() noexcept { return inner_.await_ready(); }
  // The watch is told after the awaiter is registered: the stack resumes the coroutine only
  // from its executor's next turn, so nothing has completed it yet.
  bool await_suspend(std::coroutine_handle<> waiter) noexcept {
    if (!inner_.await_suspend(waiter))
      return false;
    waiting_ = true;
    watch_->waiting(inner_.wait_now());
    return true;
  }
  decltype(auto) await_resume() {
    if (waiting_)
      watch_->waited();
    return inner_.await_resume();
  }

private:
  Awaiter inner_;
  W* watch_;
  bool waiting_ = false; // suspended, so `waited` is due at the resume
};

} // namespace vtr::net
