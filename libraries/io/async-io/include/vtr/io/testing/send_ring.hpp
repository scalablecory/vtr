// io::send_ring: one large buffer used as a ring for writes to a stream.hpp `stream`
// (decision 0054 item 17; the review's 06-streams.md, "The send ring"). The producer
// reserves contiguous room, writes into it, commits it, and lends the committed slice to a
// stream write; when that write completes, the slice is released. Writes complete in the
// order issued, so releasing is a head moving forward: no free list, no count per slice.
//
//   std::span<std::byte> room = co_await ring.room(n);  // or ring.reserve(n), no wait
//   std::size_t k = produce_into(room);
//   std::span<const std::byte> out = ring.commit(k);
//   ... a coroutine of its own: co_await s.write(out, ...); ring.release(out.size());
//
// Reserved room is contiguous: when the space at the end of the buffer is too short, the
// reservation starts again at the front and the end's bytes are skipped until the head
// passes them. Releases must follow commits in order (the same total, in any split). One
// producer: one room() waits at a time. release() resumes a producer waiting in room()
// before it returns, so call it as a write's coroutine's last use of the ring's bytes.
// Single core, no locks.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::io {

// The ring over one lease (the header comment).
class send_ring {
public:
  class room_awaiter;

  // The whole storage of `storage` (its capacity) becomes the ring; the ring keeps it.
  explicit send_ring(vtr::lease storage) noexcept
      : storage_(std::move(storage)), capacity_(storage_.capacity()), end_(capacity_) {}
  send_ring(const send_ring&) = delete;
  send_ring& operator=(const send_ring&) = delete;
  ~send_ring() {
    if (waiter_)
      vtr::panic("io::send_ring: destroyed with a producer waiting for room");
  }

  [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
  // Committed bytes not yet released (skipped bytes at the end excluded).
  [[nodiscard]] std::size_t used() const noexcept { return used_; }

  // `size` contiguous free bytes, reserved until the next commit(); empty when they are not
  // free now (or `size` is 0). A later reserve() replaces an earlier one.
  std::span<std::byte> reserve(std::size_t size) noexcept {
    if (size == 0 || size > capacity_)
      return {};
    std::size_t at = 0;
    if (!wrapped_) {
      if (capacity_ - tail_ >= size)
        at = tail_;
      else if (head_ >= size || used_ == 0)
        at = 0; // wrap: the end is skipped until the head passes it
      else
        return {};
    } else if (head_ - tail_ >= size) {
      at = tail_;
    } else {
      return {};
    }
    reserved_at_ = at;
    reserved_ = size;
    return {storage_.storage() + at, size};
  }

  // Makes the first `count` bytes of the last reservation (count <= its size) a slice of the
  // ring and returns it; the rest of the reservation is free again.
  std::span<const std::byte> commit(std::size_t count) noexcept {
    VTR_ASSERT(count <= reserved_);
    reserved_ = 0;
    if (count == 0)
      return {};
    if (used_ == 0 && !wrapped_) {
      head_ = tail_ = reserved_at_; // empty: the ring restarts at the reservation
    } else if (reserved_at_ != tail_) {
      VTR_ASSERT(!wrapped_ && reserved_at_ == 0);
      end_ = tail_; // the bytes from here to the end are skipped
      wrapped_ = true;
      tail_ = 0;
    }
    std::span<const std::byte> slice{storage_.storage() + tail_, count};
    tail_ += count;
    used_ += count;
    return slice;
  }

  // Frees the oldest `count` committed bytes (count <= used()), and resumes the producer
  // waiting in room() when its room is free now.
  void release(std::size_t count) noexcept {
    VTR_ASSERT(count <= used_);
    used_ -= count;
    while (count != 0) {
      const std::size_t run = (wrapped_ ? end_ : tail_) - head_;
      const std::size_t step = count < run ? count : run;
      head_ += step;
      count -= step;
      if (wrapped_ && head_ == end_) {
        head_ = 0;
        wrapped_ = false;
        end_ = capacity_;
      }
    }
    if (used_ == 0)
      head_ = tail_ = 0;
    wake();
  }

  // Waits until reserve(size) gives room, and gives it. Throws: invalid_argument when
  // `size` is 0 or over the capacity (the room can never be free).
  room_awaiter room(std::size_t size);

private:
  void wake() noexcept;

  vtr::lease storage_;   // the ring's memory
  std::size_t capacity_; // storage_'s capacity
  std::size_t head_ = 0; // the oldest committed byte
  std::size_t tail_ = 0; // where the next commit goes
  std::size_t end_;      // while wrapped_: where the committed bytes before the wrap end
  std::size_t used_ = 0; // committed, not released
  std::size_t reserved_at_ = 0, reserved_ = 0; // the last reservation
  bool wrapped_ = false;             // the committed bytes run [head_, end_) then [0, tail_)
  std::coroutine_handle<> waiter_{}; // the producer in room(), while it waits
  room_awaiter* waiting_ = nullptr;  // its awaiter
};

// Waits for room (send_ring::room).
class send_ring::room_awaiter {
public:
  room_awaiter(send_ring& ring, std::size_t size) noexcept : ring_(&ring), size_(size) {}
  room_awaiter(const room_awaiter&) = delete;
  room_awaiter& operator=(const room_awaiter&) = delete;
  ~room_awaiter() {
    if (ring_->waiting_ == this) { // its coroutine was destroyed while it waited
      ring_->waiting_ = nullptr;
      ring_->waiter_ = {};
    }
  }

  bool await_ready() noexcept {
    room_ = ring_->reserve(size_);
    return !room_.empty();
  }
  void await_suspend(std::coroutine_handle<> awaiting) noexcept {
    if (ring_->waiter_)
      vtr::panic("io::send_ring: a second producer waits for room");
    ring_->waiter_ = awaiting;
    ring_->waiting_ = this;
  }
  std::span<std::byte> await_resume() noexcept { return room_; }

private:
  friend class send_ring;
  send_ring* ring_;
  std::size_t size_;            // the room asked for
  std::span<std::byte> room_{}; // the reservation, once free
};

inline send_ring::room_awaiter send_ring::room(std::size_t size) {
  if (size == 0 || size > capacity_)
    vtr::raise<vtr::invalid_argument>(vtr::errc::invalid_argument);
  return {*this, size};
}

inline void send_ring::wake() noexcept {
  if (!waiter_)
    return;
  room_awaiter* waiting = waiting_;
  waiting->room_ = reserve(waiting->size_);
  if (waiting->room_.empty())
    return;
  const std::coroutine_handle<> producer = std::exchange(waiter_, {});
  waiting_ = nullptr;
  producer.resume();
}

} // namespace vtr::io
