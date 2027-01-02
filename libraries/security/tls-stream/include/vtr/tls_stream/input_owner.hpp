// Who owns a stream's `in` (stream_buffers::owner). A transport read that was abandoned may write
// into `in` until the system has ended it, and the stream may be gone by then: io_uring and IOCP
// do so. With an owner each transport read has a lease of `in`, and the owner tells when the last
// one is over and the memory may go. `stream_pages` (stream_pages.hpp) does all that for a
// connection in a block of its own.
//
// For one core: the stream's, where the transport ends its reads.
#pragma once

#include <cstddef>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::tls {

// Lies beside `in`, in memory that outlives the stream: whoever holds both gives them back from
// `when_free`.
class input_owner {
public:
  using free_function = void (*)(input_owner*) noexcept;

  input_owner() = default;
  input_owner(const input_owner&) = delete;
  input_owner& operator=(const input_owner&) = delete;

  // For the stream: `room`, a part of `in`, for one transport read. One at a time (asserted).
  [[nodiscard]] vtr::lease lend(std::span<std::byte> room) noexcept {
    VTR_ASSERT(!lent_);
    lent_ = true;
    return vtr::lease::lend(room, *this);
  }
  // For the lease.
  void give_back() noexcept {
    lent_ = false;
    if (then_ != nullptr)
      then_(this);
  }
  // Whether a read has `in`.
  [[nodiscard]] bool lent() const noexcept { return lent_; }
  // Once the stream is gone: calls `then` when no read has `in`, now or later. It may end this.
  void when_free(free_function then) noexcept {
    if (lent_)
      then_ = then;
    else
      then(this);
  }

private:
  free_function then_ = nullptr; // set while the stream is gone and a read still has `in`
  bool lent_ = false;
};

} // namespace vtr::tls
