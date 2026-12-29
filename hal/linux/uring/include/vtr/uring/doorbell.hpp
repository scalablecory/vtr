// A doorbell that any thread rings to wake the core owning a ring (decision 0029's targeted
// wakeup, hosted): an eventfd whose read is an operation on the owner's ring, so a core
// asleep in ring::wait wakes when another core rings it. Rings are counted, so a ring
// before the wait is not lost, and rings before one read wake it once.
//
// Use it with sync::wake_flag so producers ring only when the consumer is about to sleep:
//   producer: inbox.try_push(m); if (flag.should_ring()) bell.ring();
//   consumer: nothing drained -> flag.prepare_sleep(); still nothing -> co_await bell.wait();
//             flag.awake();
//
// Close it (on the owner's thread, before its ring) only when no producer can ring it any
// more: a producer rings after its push, so the consumer may drain the message and stop
// before the ring; closing then races the write, and a reused descriptor number would
// take a stray count. Count the producers out first (examples/multicore-http: a latch).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vtr/uring/net.hpp>

namespace vtr::uring {

// An eventfd waited on through the owner's ring; see the top of this file.
class doorbell {
public:
  doorbell() noexcept = default;
  // A doorbell whose waits run on `r` (the owning core's ring, which must outlive it); the
  // errno of eventfd(2) on failure.
  static io::result<doorbell> open(uring::ring& r) noexcept;

  // Any thread, any time (one write(2)).
  void ring() noexcept;
  // The owning core: completes once the doorbell has rung since the last wait (status: the
  // bytes read, 8; the count of rings, consumed, is then rings()). The doorbell must not
  // move while a wait is pending (the count is read into it); a canceled wait completes
  // with error::canceled.
  io::slot_awaiter<read_ops> wait(io::cancel_token t = {}) noexcept {
    return {h_.owner(), vtr::lease::borrow(buf_), h_.fd(), t};
  }
  // The rings the last completed wait consumed.
  [[nodiscard]] std::uint64_t rings() const noexcept {
    std::uint64_t n = 0;
    std::memcpy(&n, buf_.data(), sizeof n);
    return n;
  }
  [[nodiscard]] bool valid() const noexcept { return h_.valid(); }

private:
  fd_handle h_;                    // the eventfd and the owner's ring
  std::array<std::byte, 8> buf_{}; // the count the last wait read
};

// For sync::mailbox and sync::workers (decision 0283). Throws: out_of_space (no_descriptors,
// no_buffer_space), or io_failure, when Linux refuses the eventfd.
inline doorbell doorbell_for(ring& on) {
  io::result<doorbell> made = doorbell::open(on);
  if (!made)
    io::raise_failure(made.error());
  return std::move(*made);
}

} // namespace vtr::uring
