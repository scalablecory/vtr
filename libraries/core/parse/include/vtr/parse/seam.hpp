// The seam iterator and the wrapper that runs a kernel (kernel.hpp) over a list of buffers.
//
// run_segments() is the seam-iterator strategy of file 07: the kernel's pointer
// instantiation runs over each buffer in turn. Where a buffer ends exactly between
// decisions, the next buffer starts the next pointer run. Where it ends inside one (a CR
// whose line feed is in the next buffer), the same kernel runs over a seam_iterator from the
// first undecided byte, across the seam, for one decision: once the iterator has moved, the
// kernel yields and pointers take over where it stands. That may be the same buffer still (a
// lookahead of four that moved the kernel by one byte): the next undecided byte then starts
// another seam run. So the slow instantiation decides at most a lookahead's worth of bytes
// per seam, never a token's body, and never scans over a seam to the end of a token that
// began before it. It is a separate instantiation, kept out of line and marked cold.
//
// The buffers are spans of char (a std::byte buffer is converted at the call) and must stay
// valid while the sink keeps views into them. Empty buffers are allowed anywhere.
//
// Sources: the gap review's parsing design (07-parsing.md under plan/reviews), "Seams" and
// "The wrapper and its strategies".
#pragma once

#include <cstddef>
#include <span>
#include <vtr/core/panic.hpp>
#include <vtr/parse/kernel.hpp>

namespace vtr::parse {

// The end of a seam_iterator's buffers.
struct seam_end {};

// A forward iterator over the bytes of a list of buffers, crossing each seam. It counts the
// bytes it has passed (for distance() and yield_now()). The list must outlive it.
class seam_iterator {
public:
  // At `at`, a pointer into buffers[index] or its end (then at the next byte after it).
  seam_iterator(std::span<const std::span<const char>> buffers, std::size_t index,
                const char* at) noexcept
      : buffers_(buffers), index_(index), at_(at) {
    for (std::size_t i = index; i < buffers.size(); ++i)
      left_ += buffers[i].size();
    if (index < buffers.size())
      left_ -= static_cast<std::size_t>(at - buffers[index].data());
    settle();
  }

  char operator*() const noexcept { return *at_; }
  seam_iterator& operator++() noexcept {
    ++at_;
    ++offset_;
    --left_;
    settle();
    return *this;
  }
  friend bool operator==(const seam_iterator& it, seam_end) noexcept {
    return it.index_ == it.buffers_.size();
  }

  // The buffer it stands in (buffers.size() at the end) and the pointer there.
  [[nodiscard]] std::size_t buffer() const noexcept { return index_; }
  [[nodiscard]] const char* pointer() const noexcept { return at_; }
  // Bytes passed since construction; bytes left before the end of the last buffer.
  [[nodiscard]] std::size_t offset() const noexcept { return offset_; }
  [[nodiscard]] std::size_t left() const noexcept { return left_; }
  // Bytes from here to the end of the buffer it stands in (0 at the end).
  [[nodiscard]] std::size_t room() const noexcept {
    return index_ < buffers_.size()
               ? static_cast<std::size_t>(buffers_[index_].data() + buffers_[index_].size() - at_)
               : 0;
  }

private:
  // Moves past the end of each buffer it stands at the end of.
  void settle() noexcept {
    while (index_ < buffers_.size() && at_ == buffers_[index_].data() + buffers_[index_].size()) {
      ++index_;
      at_ = index_ < buffers_.size() ? buffers_[index_].data() : nullptr;
    }
  }

  std::span<const std::span<const char>> buffers_;
  std::size_t index_;      // the buffer `at_` points into; buffers_.size() at the end
  const char* at_;         // the current byte
  std::size_t offset_ = 0; // bytes passed
  std::size_t left_ = 0;   // bytes from `at_` to the end of the last buffer
};

// The kernel helpers for the seam iterator (kernel.hpp).

// Once it has moved, wherever it stands: a second decision from here could begin with a scan
// that crosses the seam, and its bytes would be no span.
inline bool yield_now(const seam_iterator& it) noexcept { return it.offset() != 0; }
inline bool available(const seam_iterator& it, seam_end, std::size_t count) noexcept {
  return it.left() >= count;
}
inline char peek(seam_iterator it, std::size_t ahead) noexcept {
  for (; ahead != 0; --ahead)
    ++it;
  return *it;
}
inline std::size_t distance(const seam_iterator& from, const seam_iterator& to) noexcept {
  return to.offset() - from.offset();
}
inline std::size_t distance(const seam_iterator& from, seam_end) noexcept { return from.left(); }
// [first, last) as a span. A kernel hands the sink pieces that lie in one buffer: one that
// crosses a seam is a broken kernel, and panics. A kernel is not broken this way if it hands
// over what a scan passed before it returns need_more (kernel.hpp).
inline std::span<const char> span_of(const seam_iterator& first,
                                     const seam_iterator& last) noexcept {
  const std::size_t count = last.offset() - first.offset();
  if (count == 0)
    return {};
  VTR_ASSERT(count <= first.room());
  return {first.pointer(), count};
}

// Where a run over a list of buffers stopped: a buffer's index and the offset in it.
struct position {
  std::size_t buffer = 0;
  std::size_t offset = 0;
};

namespace detail {
// The seam iterator's instantiation of the kernel: out of line and cold, so the pointer
// path stays small; it runs for a lookahead's bytes per seam.
template <class Kernel, class Sink>
[[gnu::cold, gnu::noinline]] status run_seam(Kernel& kernel, seam_iterator& it, Sink& sink) {
  return kernel.run(it, seam_end{}, sink);
}
} // namespace detail

// Runs `kernel` over `buffers` from `at` (where the last call stopped; {} the first time)
// until it is done, fails, or needs bytes past the last buffer; `at` is then where it
// stopped (for need_more, the first undecided byte: call again from there once more buffers
// are appended to the list). Never returns yielded. What the kernel throws passes through.
template <class Kernel, class Sink>
status run_segments(Kernel& kernel, std::span<const std::span<const char>> buffers, Sink& sink,
                    position& at) {
  std::size_t i = at.buffer;
  const char* p = i < buffers.size() ? buffers[i].data() + at.offset : nullptr;
  while (i < buffers.size()) {
    const char* const end = buffers[i].data() + buffers[i].size();
    status s = kernel.run(p, end, sink);
    if (s == status::need_more && p != end) { // a decision straddles the seam
      seam_iterator it(buffers, i, p);
      s = detail::run_seam(kernel, it, sink);
      i = it.buffer();
      p = it.pointer();
      if (s == status::yielded)
        continue;
      at = i < buffers.size() ? position{i, static_cast<std::size_t>(p - buffers[i].data())}
                              : position{buffers.size(), 0};
      return s;
    }
    if (s != status::need_more) {
      at = {i, static_cast<std::size_t>(p - buffers[i].data())};
      return s;
    }
    if (++i < buffers.size())
      p = buffers[i].data();
  }
  at = {buffers.size(), 0};
  return status::need_more;
}

} // namespace vtr::parse
