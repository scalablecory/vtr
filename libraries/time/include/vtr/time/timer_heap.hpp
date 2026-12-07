// Timer queue: binary min-heap of intrusive timer nodes over caller-provided storage
// (decision 0015). O(log n) insert, erase and pop; O(1) next deadline. Bounded: insert
// fails when full. The interface (insert/erase/next/pop_expired) is what callers rely on,
// so a timing wheel can replace the heap later.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/core/panic.hpp>
#include <vtr/time/time.hpp>

namespace vtr::time {

struct timer_node {
  instant when{};
  std::uint32_t heap_index = npos;
  static constexpr std::uint32_t npos = 0xffffffffu;
  [[nodiscard]] bool armed() const noexcept { return heap_index != npos; }
};

class timer_heap {
public:
  explicit timer_heap(std::span<timer_node*> storage) noexcept : slots_(storage) {}
  timer_heap(const timer_heap&) = delete;
  timer_heap& operator=(const timer_heap&) = delete;

  [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  [[nodiscard]] std::size_t capacity() const noexcept { return slots_.size(); }

  // Earliest deadline, or instant::max() if empty.
  [[nodiscard]] instant next() const noexcept { return size_ ? slots_[0]->when : instant::max(); }

  [[nodiscard]] bool insert(timer_node& n) noexcept {
    VTR_ASSERT(!n.armed());
    if (size_ == slots_.size())
      return false;
    std::size_t i = size_++;
    place(n, i);
    sift_up(i);
    return true;
  }

  void erase(timer_node& n) noexcept {
    VTR_ASSERT(n.armed() && n.heap_index < size_ && slots_[n.heap_index] == &n);
    std::size_t i = n.heap_index;
    n.heap_index = timer_node::npos;
    --size_;
    if (i == size_)
      return;
    place(*slots_[size_], i);
    sift_down(i);
    sift_up(i);
  }

  // Removes and returns the earliest node if it is due at `now`, else nullptr.
  timer_node* pop_expired(instant now) noexcept {
    if (!size_ || slots_[0]->when > now)
      return nullptr;
    timer_node* n = slots_[0];
    erase(*n);
    return n;
  }

private:
  void place(timer_node& n, std::size_t i) noexcept {
    slots_[i] = &n;
    n.heap_index = static_cast<std::uint32_t>(i);
  }
  void sift_up(std::size_t i) noexcept {
    while (i > 0) {
      std::size_t p = (i - 1) / 2;
      if (!(slots_[i]->when < slots_[p]->when))
        break;
      swap(i, p);
      i = p;
    }
  }
  void sift_down(std::size_t i) noexcept {
    for (;;) {
      std::size_t l = 2 * i + 1, r = l + 1, m = i;
      if (l < size_ && slots_[l]->when < slots_[m]->when)
        m = l;
      if (r < size_ && slots_[r]->when < slots_[m]->when)
        m = r;
      if (m == i)
        return;
      swap(i, m);
      i = m;
    }
  }
  void swap(std::size_t a, std::size_t b) noexcept {
    timer_node* t = slots_[a];
    place(*slots_[b], a);
    place(*t, b);
  }

  std::span<timer_node*> slots_;
  std::size_t size_ = 0;
};

// Convenience: a heap with inline storage.
template <std::size_t N>
class fixed_timer_heap : public timer_heap {
public:
  fixed_timer_heap() noexcept : timer_heap(std::span<timer_node*>(storage_)) {}

private:
  timer_node* storage_[N]{};
};

} // namespace vtr::time
