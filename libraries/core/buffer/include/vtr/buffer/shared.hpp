// Reference-counted immutable storage and retained slices (decision 0012).
//
// A lease is converted into shared storage by `share()`: a small control block is placed in
// the lease's headroom (so there is no separate allocation) and the active region becomes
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
  ~basic_slice() { reset(); }

  void reset() noexcept {
    if (c_ && c_->count.decrement()) {
      auto* c = c_;
      release_fn r = c->release;
      void* ctx = c->ctx;
      std::byte* s = c->storage;
      c->~shared_control<Counter>();
      if (r)
        r(ctx, s);
    }
    c_ = nullptr;
    offset_ = size_ = 0;
  }

  [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
  [[nodiscard]] std::uint32_t size() const noexcept { return size_; }
  [[nodiscard]] std::span<const std::byte> bytes() const noexcept {
    return c_ ? std::span<const std::byte>(c_->storage + offset_, size_)
              : std::span<const std::byte>();
  }
  // A narrower slice sharing the same storage.
  [[nodiscard]] basic_slice sub(std::uint32_t off, std::uint32_t n) const noexcept {
    VTR_ASSERT(off <= size_ && n <= size_ - off);
    basic_slice s(*this);
    s.offset_ += off;
    s.size_ = n;
    return s;
  }
  void trim_front(std::uint32_t n) noexcept {
    VTR_ASSERT(n <= size_);
    offset_ += n;
    size_ -= n;
  }
  [[nodiscard]] std::uint32_t use_count() const noexcept { return c_ ? c_->count.value() : 0; }
  // Bytes of backing storage this slice keeps alive (for retention budgets).
  [[nodiscard]] std::uint32_t backing_capacity() const noexcept { return c_ ? c_->capacity : 0; }

  template <class C>
  friend basic_slice<C> share(lease&& l) noexcept;

private:
  basic_slice(shared_control<Counter>* c, std::uint32_t off, std::uint32_t n) noexcept
      : c_(c), offset_(off), size_(n) {}
  shared_control<Counter>* c_ = nullptr;
  std::uint32_t offset_ = 0;
  std::uint32_t size_ = 0;
};

using local_slice = basic_slice<local_count>;
using shared_slice = basic_slice<atomic_count>;

// Headroom to reserve for share(): sizeof(shared_control<Counter>), which is all share()
// needs, rounded up to alignof(std::max_align_t), so that a lease cleared to it keeps its
// active region as aligned as its storage (a header parsed in place stays aligned).
template <class Counter>
inline constexpr std::uint32_t share_headroom =
    static_cast<std::uint32_t>((sizeof(shared_control<Counter>) + alignof(std::max_align_t) - 1) /
                               alignof(std::max_align_t) * alignof(std::max_align_t));

// Converts an exclusive lease into shared storage and returns a slice of its active region.
// The control block goes at the start of the storage, so share() requires only
// headroom() >= sizeof(shared_control<Counter>) (asserted), and storage aligned for it;
// share_headroom<Counter> is that bound rounded up for the payload's alignment.
template <class Counter>
basic_slice<Counter> share(lease&& l) noexcept {
  VTR_ASSERT(!l.empty());
  VTR_ASSERT(l.headroom() >= sizeof(shared_control<Counter>));
  VTR_ASSERT(reinterpret_cast<std::uintptr_t>(l.storage()) % alignof(shared_control<Counter>) == 0);
  std::uint32_t off = l.offset(), n = l.size(), cap = l.capacity();
  auto raw = l.detach();
  auto* c = ::new (static_cast<void*>(raw.storage))
      shared_control<Counter>{Counter{}, raw.release, raw.ctx, raw.storage, cap};
  return basic_slice<Counter>(c, off, n);
}

} // namespace vtr
