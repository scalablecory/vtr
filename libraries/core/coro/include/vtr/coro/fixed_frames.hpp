// Memory for a fixed number of coroutines, which the program names (decision 0252 item 15):
//
//   vtr::fixed_frames<2, 512> frames; // two frames at once, of up to 512 bytes each
//   vtr::start(order(std::allocator_arg, frames, loop));
//
// One frame lies in one slot. A frame that is too large, and one too many, ends the program:
// "out of memory: fixed_frames, 576 bytes", with what the frame asks for (decision 0295). It
// is for a program without a heap, whose coroutines are counted; every other program needs
// no such thing, since the default pool grows and shrinks.
//
// The compiler decides how large a frame is, and it differs between compilers and between
// builds. Run the program with slots that are large enough, ask `largest()`, and round up.
//
// Used by one thread (core). The frames go before it does.
#pragma once

#include <cstddef>
#include <vtr/allocators/allocator.hpp>
#include <vtr/core/out_of_memory.hpp>
#include <vtr/core/panic.hpp>

namespace vtr {

// `Slots` frames of up to `Bytes` each, as an allocator for coroutines (the header comment).
template <std::size_t Slots, std::size_t Bytes>
class fixed_frames {
  static_assert(Slots > 0 && Bytes > 0);
  static constexpr std::size_t alignment = 64; // what a frame of 64 bytes and more asks for

public:
  constexpr fixed_frames() noexcept = default;
  fixed_frames(const fixed_frames&) = delete;
  fixed_frames& operator=(const fixed_frames&) = delete;
  ~fixed_frames() { VTR_ASSERT(in_use_ == 0); }

  // The largest that was asked for, with the words that vtr adds behind a frame: what Bytes
  // has to be.
  [[nodiscard]] std::size_t largest() const noexcept { return largest_; }
  // Frames that live now.
  [[nodiscard]] std::size_t in_use() const noexcept { return in_use_; }

  // The two calls of an allocator (vtr/allocators/allocator.hpp), for the coroutines.
  void* allocate(std::size_t size, std::size_t align = alloc::natural) noexcept {
    if (size > largest_)
      largest_ = size;
    if (size > Bytes || alloc::resolve_alignment(size, align) > alignment)
      vtr::out_of_memory("fixed_frames", size);
    slot* s = free_;
    if (s)
      free_ = s->next;
    else if (used_ < Slots)
      s = &slots_[used_++];
    else
      vtr::out_of_memory("fixed_frames", size);
    ++in_use_;
    return s->room;
  }
  void deallocate(void* frame, std::size_t, std::size_t = alloc::natural) noexcept {
    auto* s = static_cast<slot*>(frame);
    VTR_ASSERT(in_use_ > 0);
    s->next = free_;
    free_ = s;
    --in_use_;
  }

private:
  union slot {
    alignas(alignment) std::byte room[Bytes];
    slot* next; // while it is free: the next one that was given back
    constexpr slot() noexcept : next(nullptr) {}
  };
  slot slots_[Slots];
  slot* free_ = nullptr;    // the last one given back
  std::size_t used_ = 0;    // slots ever given out; the ones behind it are free too
  std::size_t in_use_ = 0;  // frames that live now
  std::size_t largest_ = 0; // of all that were asked for
};

} // namespace vtr
