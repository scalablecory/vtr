// Reference-counted immutable storage and retained slices (decision 0012).
//
// A lease is converted into shared storage by `share()`: a small control block is placed in
// the lease's own free room (so there is no separate allocation) and the active region becomes
// immutable. Slices reference a sub-range and keep the storage alive. The counter policy
// is a template parameter: `local_count` (plain integer, one core) or `atomic_count`
// (cross-core). A local slice must not be handed to another core.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>

namespace vtr {

struct local_count {
  std::uint32_t n = 1;
  void increment() noexcept { ++n; }
  bool decrement() noexcept { return --n == 0; } // true when last reference dropped
  std::uint32_t value() const noexcept { return n; }
};

// For slices that several threads hold. The release function runs on whichever of them drops
// the last one, so the pool or the owner that it tells has to allow that.
struct atomic_count {
  std::atomic<std::uint32_t> n{1};
  void increment() noexcept { n.fetch_add(1, std::memory_order_relaxed); }
  // The last one sees all that the others did with the storage (acquire). Not a fence for the
  // last alone, which ThreadSanitizer does not model and which costs AArch64 a barrier.
  bool decrement() noexcept { return n.fetch_sub(1, std::memory_order_acq_rel) == 1; }
  std::uint32_t value() const noexcept { return n.load(std::memory_order_relaxed); }
};

template <class Counter>
struct shared_control {
  Counter count;
  release_fn release;
  void* ctx;
  std::byte* storage;
  std::uint32_t capacity;
};

template <class Counter>
class basic_slice {
public:
  basic_slice() noexcept = default;
  basic_slice(const basic_slice& o) noexcept : c_(o.c_), offset_(o.offset_), size_(o.size_) {
    if (c_)
      c_->count.increment();
  }
  basic_slice(basic_slice&& o) noexcept
      : c_(std::exchange(o.c_, nullptr)), offset_(std::exchange(o.offset_, 0)),
        size_(std::exchange(o.size_, 0)) {} // moved-from: empty, as after reset()
  basic_slice& operator=(basic_slice o) noexcept {
    std::swap(c_, o.c_);
    std::swap(offset_, o.offset_);
    std::swap(size_, o.size_);
    return *this;
  }
  ~basic_slice() { drop(c_); }

  // Lets go of the storage; the last slice of it gives it back. This slice is empty before
  // the release function runs, so that one may fill it again.
  void reset() noexcept {
    offset_ = size_ = 0;
    drop(std::exchange(c_, nullptr));
  }

  // Whether it holds storage: false for what share() returns when it has no room.
  explicit operator bool() const noexcept { return c_ != nullptr; }
  [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
  [[nodiscard]] std::uint32_t size() const noexcept { return size_; }
  [[nodiscard]] std::span<const std::byte> bytes() const noexcept {
    return c_ ? std::span<const std::byte>(c_->storage + offset_, size_)
              : std::span<const std::byte>();
  }
  // A narrower slice sharing the same storage.
  [[nodiscard]] basic_slice sub(std::size_t off, std::size_t n) const noexcept {
    VTR_ASSERT(off <= size_ && n <= size_ - off);
    basic_slice s(*this);
    s.offset_ += static_cast<std::uint32_t>(off);
    s.size_ = static_cast<std::uint32_t>(n);
    return s;
  }
  void trim_front(std::size_t n) noexcept {
    VTR_ASSERT(n <= size_);
    offset_ += static_cast<std::uint32_t>(n);
    size_ -= static_cast<std::uint32_t>(n);
  }
  [[nodiscard]] std::uint32_t use_count() const noexcept { return c_ ? c_->count.value() : 0; }
  // Bytes of backing storage this slice keeps alive (for retention budgets).
  [[nodiscard]] std::uint32_t backing_capacity() const noexcept { return c_ ? c_->capacity : 0; }

  template <class C>
  friend basic_slice<C> share(lease&& l) noexcept;

private:
  basic_slice(shared_control<Counter>* c, std::uint32_t off, std::uint32_t n) noexcept
      : c_(c), offset_(off), size_(n) {}
  static void drop(shared_control<Counter>* c) noexcept {
    if (c == nullptr || !c->count.decrement())
      return;
    const release_fn release = c->release;
    void* const ctx = c->ctx;
    std::byte* const storage = c->storage;
    c->~shared_control<Counter>();
    if (release)
      release(ctx, storage);
  }

  shared_control<Counter>* c_ = nullptr;
  std::uint32_t offset_ = 0;
  std::uint32_t size_ = 0;
};

using local_slice = basic_slice<local_count>;
using shared_slice = basic_slice<atomic_count>;

// Headroom that is always enough for share() when the storage is aligned as `new` aligns it:
// sizeof(shared_control<Counter>), rounded up to alignof(std::max_align_t), so that a lease
// cleared to it keeps its active region as aligned as its storage (a header parsed in place
// stays aligned). Only a message that may fill its storage to the end needs it. A header put
// in front with prepend() uses it up: clear to this much and the header's length.
template <class Counter = local_count>
inline constexpr std::uint32_t share_headroom =
    static_cast<std::uint32_t>((sizeof(shared_control<Counter>) + alignof(std::max_align_t) - 1) /
                               alignof(std::max_align_t) * alignof(std::max_align_t));

// Converts an exclusive lease into shared storage and returns a slice of its active region.
// The control block needs sizeof(shared_control<Counter>) bytes, aligned for it, in the
// storage itself: in front of the active region, or else behind it. When neither has the
// room, the slice is empty (false) and the caller still has the lease. So is the slice of an
// empty lease, which a pool gives when it has none left.
// The block overwrites what lies there: a view of bytes that trim_front() or trim_back() left
// out ends here, one of the active region goes on.
//
// The count is the one core's by default, since a slice does not go to another thread unless
// somebody sends it there. Who does writes share<atomic_count>(...), and the slices have
// another type, shared_slice, so the two are not mixed up.
template <class Counter = local_count>
[[nodiscard]] basic_slice<Counter> share(lease&& whole) noexcept {
  using control = shared_control<Counter>;
  const auto to_aligned = [](const std::byte* place) {
    return -reinterpret_cast<std::uintptr_t>(place) % alignof(control);
  };
  std::byte* place = whole.storage();
  if (whole.headroom() < to_aligned(place) + sizeof(control)) {
    place = whole.spare().data();
    if (whole.tailroom() < to_aligned(place) + sizeof(control))
      return {};
  }
  place += to_aligned(place);
  const std::uint32_t offset = whole.offset(), size = whole.size(), capacity = whole.capacity();
  const auto raw = whole.detach();
  auto* const counted = ::new (static_cast<void*>(place))
      control{Counter{}, raw.release, raw.ctx, raw.storage, capacity};
  return basic_slice<Counter>(counted, offset, size);
}

} // namespace vtr
