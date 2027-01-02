// What has arrived at an end of a simulated stream and is not consumed: every delivery is a
// piece of memory of its own, so a reader meets the seams that real buffers have. Bytes that were
// consumed are overwritten, and a piece goes when its last byte does: who still looks at them
// reads nonsense, or what AddressSanitizer stops.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <span>
#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::sim::detail {

// The pieces, in their order. `counter` counts the bytes of all pieces that exist, those that only
// a lease holds too, and outlives them.
class arrived {
public:
  explicit arrived(std::size_t& counter) noexcept : counter_(&counter) {}
  arrived(const arrived&) = delete;
  arrived& operator=(const arrived&) = delete;
  ~arrived() { clear(); }

  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
  // The first piece's bytes that are not consumed.
  [[nodiscard]] std::span<const std::byte> first() const noexcept {
    return pieces_.empty() ? std::span<const std::byte>{}
                           : std::span<const std::byte>(pieces_.front()->bytes).subspan(used_);
  }

  void append(std::vector<std::byte> bytes) {
    if (bytes.empty())
      return;
    size_ += bytes.size();
    *counter_ += bytes.size();
    pieces_.push_back(new piece{std::move(bytes), counter_});
  }
  // Consumes bytes of the first piece.
  void consume(std::size_t count) noexcept {
    VTR_ASSERT(count <= first().size()); // more was consumed than data() shows
    if (count == 0)
      return;
    std::memset(pieces_.front()->bytes.data() + used_, 0xdd, count);
    pass(count);
  }
  // Gives bytes of the first piece away. The lease holds the piece.
  vtr::lease take(std::size_t count) noexcept {
    VTR_ASSERT(count != 0 && count <= first().size()); // more was taken than data() shows
    piece& from = *pieces_.front();
    ++from.holders;
    vtr::lease given(from.bytes.data() + used_, static_cast<std::uint32_t>(count), &piece::release,
                     &from);
    given.commit(static_cast<std::uint32_t>(count));
    pass(count);
    return given;
  }
  // Puts all that is there into one piece.
  void join() {
    if (pieces_.size() < 2)
      return;
    std::vector<std::byte> whole;
    whole.reserve(size_);
    std::size_t from = used_;
    for (piece* const p : pieces_) {
      whole.insert(whole.end(), p->bytes.begin() + static_cast<std::ptrdiff_t>(from),
                   p->bytes.end());
      from = 0;
    }
    clear();
    append(std::move(whole));
  }
  // Copies as much as fits to `out`, and consumes it.
  std::size_t read(std::span<std::byte> out) noexcept {
    std::size_t copied = 0;
    while (copied < out.size() && size_ != 0) {
      const std::size_t n = std::min(out.size() - copied, first().size());
      std::memcpy(out.data() + copied, first().data(), n);
      consume(n);
      copied += n;
    }
    return copied;
  }
  void clear() noexcept {
    for (piece* const p : pieces_)
      piece::drop(p);
    pieces_.clear();
    size_ = used_ = 0;
  }

private:
  // A delivery's bytes, held by the list and by each lease of a part of them.
  struct piece {
    std::vector<std::byte> bytes;
    std::size_t* counter;
    unsigned holders = 1;

    static void drop(piece* p) noexcept {
      if (--p->holders != 0)
        return;
      *p->counter -= p->bytes.size();
      delete p;
    }
    static void release(void* p, std::byte*) noexcept { drop(static_cast<piece*>(p)); }
  };

  void pass(std::size_t count) noexcept {
    used_ += count;
    size_ -= count;
    if (used_ == pieces_.front()->bytes.size()) {
      piece::drop(pieces_.front());
      pieces_.pop_front();
      used_ = 0;
    }
  }

  std::deque<piece*> pieces_;
  std::size_t used_ = 0; // of the first piece
  std::size_t size_ = 0; // in all pieces, without what was used
  std::size_t* counter_;
};

} // namespace vtr::sim::detail
