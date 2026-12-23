// What a server's accept loop does after an accept that returned no stream: one copy for
// every server (http, http2, the web hosts' HTTPS and bulk services, the examples), so
// each loop's failure path is
//
//   auto s = co_await listener.accept(stop);
//   if (!s) {
//     if (!co_await gate.after(s.error(), timers, backoff, stats.active, stats.accept_errors,
//                              stop))
//       co_return;
//     continue;
//   }
//
// and the server calls gate.connection_ended() wherever one of its connections ends.
//
// A failure is not a timeout (decision 0124 item 3): nothing is retried at once except a
// connection its peer gave up before it was taken.
// - canceled, closed: the loop stops (every later accept fails too).
// - connection_aborted, connection_reset: counted, and the next accept at once.
// - no_descriptors (EMFILE, ENFILE) while the server has connections: counted, and the
//   loop waits for one of them to end (connection_ended), with no timer: that is the
//   event that frees a descriptor. Given another `wake` token (a listener whose backend
//   defers a descriptor's close past its connection's end: accept_loop.hpp), the loop
//   waits for that token instead, fired when a descriptor is actually free.
// - no_descriptors with none, no_buffer_space (the kernel's ENOMEM or ENOBUFS, a table
//   that cannot grow) and any other code: counted, and the loop pauses for `backoff`
//   (io::pause_until), since no event of the server's own says when memory or another
//   process's descriptors come back.
// The waits end early on `stop`. Single-threaded, as the loop and its connections: one
// core.
#pragma once

#include <cstdint>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/timer.hpp>

namespace vtr::io {

// What an accept loop does after an accept that returned no stream (the header comment).
enum class accept_action : std::uint8_t {
  stop,           // stopping, or the listener is closed: every later accept fails too
  retry_now,      // a peer aborted before its connection was taken; the next one may be fine
  wait_for_close, // no descriptor free: wait for one of the server's connections to end
  back_off        // memory, another process's descriptors or the device: wait, retry
};
// `active`: the server's connections now.
constexpr accept_action after_failed_accept(error code, std::uint64_t active) noexcept {
  switch (code) {
  case error::canceled:
  case error::closed:
    return accept_action::stop;
  case error::connection_aborted:
  case error::connection_reset:
    return accept_action::retry_now;
  case error::no_descriptors:
    return active != 0 ? accept_action::wait_for_close : accept_action::back_off;
  default:
    return accept_action::back_off;
  }
}

// The wait accept_gate::after returns (the header comment): awaiting it gives false when
// the loop stops. Lives in the awaiting frame; not moved. While it waits for a close it is
// registered on `ended` (the gate's source, or the caller's wake token), whose request
// wakes it.
template <timer_service Timers>
class accept_wait : cancel_registration {
public:
  accept_wait(cancel_token ended, accept_action action, Timers& timers, time::instant until,
              cancel_token stop) noexcept
      : action_(action), woken_(stop), stop_(stop),
        sleep_(timers.sleep_until(until, woken_.token())) {
    if (action_ == accept_action::wait_for_close)
      (void)ended.register_callback(*this, &wake);
  }
  accept_wait(const accept_wait&) = delete;
  accept_wait& operator=(const accept_wait&) = delete;
  ~accept_wait() { unregister(); }

  bool await_ready() noexcept {
    if (action_ == accept_action::stop || action_ == accept_action::retry_now)
      return true;
    return sleep_.await_ready();
  }
  template <class Promise>
  auto await_suspend(std::coroutine_handle<Promise> loop) noexcept {
    return sleep_.await_suspend(loop);
  }
  bool await_resume() noexcept {
    if (action_ == accept_action::stop)
      return false;
    if (action_ != accept_action::retry_now)
      (void)sleep_.await_resume();
    return !stop_.requested();
  }

private:
  static void wake(cancel_registration* self) noexcept {
    static_cast<accept_wait*>(self)->woken_.source().request_cancel();
  }

  accept_action action_;
  linked_cancel_source woken_; // stop, or a connection's end
  cancel_token stop_;
  decltype(std::declval<Timers&>().sleep_until(time::instant{}, cancel_token{})) sleep_;
};

// The failure path of a server's accept loops (the header comment): one per server, for
// each of its loops (a plain and a TLS listener share it). It must outlive every wait it
// returns.
class accept_gate {
public:
  accept_gate() = default;
  accept_gate(const accept_gate&) = delete;
  accept_gate& operator=(const accept_gate&) = delete;

  // For the server's connections: one ended, so a descriptor may be free; wakes every loop
  // waiting on no_descriptors.
  void connection_ended() noexcept {
    ended_.request_cancel(); // runs each waiting loop's wake, and drops its registration
    ended_.reset();
  }

  // What connection_ended() fires: the wake of a wait for a close by default.
  [[nodiscard]] cancel_token connection_ends() noexcept { return ended_.token(); }

  // The wait after an accept that failed with `code`, the server holding `active`
  // connections: adds one to `out_errors` (the server's accept_errors) unless it stops the
  // loop. Awaited, false when the loop stops (`code` ends it, or `stop` was requested). A
  // wait for a close waits for `wake` (the header comment): connection_ends(), or a
  // listener's token for a descriptor actually freed.
  template <timer_service Timers>
  accept_wait<Timers> after(error code, Timers& timers, time::duration backoff,
                            std::uint64_t active, std::uint64_t& out_errors, cancel_token stop,
                            cancel_token wake) noexcept {
    const accept_action action = after_failed_accept(code, active);
    if (action != accept_action::stop)
      ++out_errors;
    time::instant until = timers.now(); // stop and retry_now do not sleep
    if (action == accept_action::back_off)
      until = until + backoff;
    else if (action == accept_action::wait_for_close)
      until = time::instant::max();
    return accept_wait<Timers>(wake, action, timers, until, stop);
  }
  // As above, woken by connection_ended().
  template <timer_service Timers>
  accept_wait<Timers> after(error code, Timers& timers, time::duration backoff,
                            std::uint64_t active, std::uint64_t& out_errors,
                            cancel_token stop) noexcept {
    return after(code, timers, backoff, active, out_errors, stop, ended_.token());
  }

private:
  cancel_source ended_; // the loops waiting for a close are registered here; never left set
};

} // namespace vtr::io
