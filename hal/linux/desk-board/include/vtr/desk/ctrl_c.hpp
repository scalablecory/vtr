// Ctrl-C and `kill` as a token, for a program that ends well: it gives its address back to the
// network, and closes what it has open.
//
//   desk::ctrl_c off(ring);
//   run(ring, serve(off.token()));
//
// The first Ctrl-C (SIGINT) or `kill` (SIGTERM) requests the token of every ctrl_c that there is.
// After it, the signal does again what it does to a program that knows nothing of it: a second
// one ends a program that does not end by itself. A signal that the process was started to ignore,
// as SIGINT with nohup or behind `&` in a script, stays ignored.
//
// The two signals belong to the process. They are taken by the first ctrl_c, and what the process
// did with them before is back when the last one is gone. sigaction(2), signal-safety(7).
#pragma once

#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/uring/ring.hpp>

namespace vtr::desk {

// It belongs to the ring's thread, and is not moved. The ring outlives it, and the token is
// requested in one of the ring's turns, which the signal wakes.
class ctrl_c {
public:
  // Throws: `io_failure` (desk::error::no_room) when the process has no descriptor left, or has 16
  // of these, or the ring has no room for its read; `out_of_space` without memory.
  explicit ctrl_c(uring::ring& ring);
  ctrl_c(const ctrl_c&) = delete;
  ctrl_c& operator=(const ctrl_c&) = delete;
  // Waits for nothing, and resumes nobody.
  ~ctrl_c();

  [[nodiscard]] io::cancel_token token() noexcept { return pressed_.token(); }

private:
  task<void> wait_for_it();

  uring::ring* ring_;
  int bell_; // an eventfd that the signal's handler rings
  io::cancel_source pressed_;
  task<void> waits_;
};

} // namespace vtr::desk
