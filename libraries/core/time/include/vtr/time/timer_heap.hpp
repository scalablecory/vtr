// Timer queue: an intrusive pairing heap of timer nodes (decision 0093, amending 0015).
// The links live in the node, so the heap has no storage of its own and no capacity:
// insert cannot fail. O(1) insert and next deadline; amortized O(log n) erase and pop.
// The interface (insert/erase/next/pop_expired) is what callers rely on.
//
// Equal deadlines pop in an order fixed by the sequence of operations (the heap is
// deterministic), not necessarily the order of insertion: neither this heap nor the
// binary heap it replaced promises that.
#pragma once

#include <cstddef>
#include <vtr/core/panic.hpp>
#include <vtr/time/time.hpp>

namespace vtr::time {

// A node lives in its waiter's frame or operation state; the heap never owns it. Erase
// it before destroying it. The heap points at its nodes, so one stays where it was made:
// it is neither copied nor moved, and nor is a type that derives from it.
struct timer_node {
  timer_node() noexcept = default;
  timer_node(const timer_node&) = delete;
  timer_node& operator=(const timer_node&) = delete;

  instant when{};
  [[nodiscard]] bool armed() const noexcept { return prev_ != nullptr; }

private:
  friend class timer_heap;
  timer_node* child_ = nullptr; // first child
  timer_node* next_ = nullptr;  // next sibling
  // Previous sibling, the parent when this is a first child, this node itself when it is
  // the root, null when not in a heap.
  timer_node* prev_ = nullptr;
};

class timer_heap {
public:
  timer_heap() noexcept = default;
  timer_heap(const timer_heap&) = delete;
  timer_heap& operator=(const timer_heap&) = delete;

  [[nodiscard]] bool empty() const noexcept { return root_ == nullptr; }
  // How many are in it, but for those that were left out of the count.
  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  // Leaves one of the nodes in it out of size(), and counts one of these again: before it is
  // erased, or right after it was popped.
  void leave_out_one() noexcept { --size_; }
  void count_one_again() noexcept { ++size_; }

  // Earliest deadline, or instant::max() if empty.
  [[nodiscard]] instant next() const noexcept { return root_ ? root_->when : instant::max(); }

  // The earliest node, which stays in; nullptr if empty.
  [[nodiscard]] timer_node* first() const noexcept { return root_; }

  void insert(timer_node& n) noexcept {
    VTR_ASSERT(!n.armed());
    n.child_ = nullptr;
    n.next_ = nullptr;
    ++size_;
    set_root(root_ ? link(root_, &n) : &n);
  }

  // True if `n` is armed in this heap: climbs n's links to its root, so it costs the
  // node's depth plus its older siblings (up to the heap's size). For debug checks.
  [[nodiscard]] bool contains(const timer_node& n) const noexcept {
    if (!n.armed())
      return false;
    const timer_node* c = &n;
    while (c->prev_ != c)
      c = c->prev_; // the previous sibling, or the parent of a first child
    return c == root_;
  }

  void erase(timer_node& n) noexcept {
    // A root that is not this heap's: another heap's node, caught where it is cheap.
    VTR_ASSERT(n.armed() && (n.prev_ != &n || root_ == &n));
    // Any other heap's node, caught by the climb (VTR_DEBUG_CHECKS): a node is erased
    // only by the heap, and so the executor, that armed it (decision 0093).
    VTR_DEBUG_ASSERT(contains(n));
    --size_;
    if (&n == root_) {
      set_root(merge_pairs(n.child_));
    } else {
      // Unlink n (with its subtree) from its parent's child list.
      if (n.prev_->child_ == &n)
        n.prev_->child_ = n.next_;
      else
        n.prev_->next_ = n.next_;
      if (n.next_)
        n.next_->prev_ = n.prev_;
      if (timer_node* sub = merge_pairs(n.child_))
        set_root(link(root_, sub));
    }
    n.prev_ = nullptr;
    n.child_ = nullptr;
    n.next_ = nullptr;
  }

  // Removes and returns the earliest node if it is due at `now`, else nullptr.
  timer_node* pop_expired(instant now) noexcept {
    if (!root_ || root_->when > now)
      return nullptr;
    timer_node* n = root_;
    erase(*n);
    return n;
  }

private:
  void set_root(timer_node* r) noexcept {
    root_ = r;
    if (r) {
      r->prev_ = r;
      r->next_ = nullptr;
    }
  }

  // Links two detached trees; the one with the later deadline becomes the first child of
  // the other. A tie keeps `a` on top.
  static timer_node* link(timer_node* a, timer_node* b) noexcept {
    if (b->when < a->when) {
      timer_node* t = a;
      a = b;
      b = t;
    }
    b->next_ = a->child_;
    if (a->child_)
      a->child_->prev_ = b;
    b->prev_ = a;
    a->child_ = b;
    return a;
  }

  // Two-pass merge of a sibling list: link pairs left to right, then fold the results
  // right to left. Iterative, so a long list (n inserts and no pop) uses no stack.
  static timer_node* merge_pairs(timer_node* first) noexcept {
    timer_node* pairs = nullptr; // the linked pairs, last first (through next_)
    while (first) {
      timer_node* a = first;
      timer_node* b = a->next_;
      if (!b) {
        a->next_ = pairs;
        pairs = a;
        break;
      }
      first = b->next_;
      timer_node* p = link(a, b);
      p->next_ = pairs;
      pairs = p;
    }
    if (!pairs)
      return nullptr;
    timer_node* r = pairs;
    pairs = pairs->next_;
    while (pairs) {
      timer_node* nx = pairs->next_;
      r = link(pairs, r);
      pairs = nx;
    }
    return r;
  }

  timer_node* root_ = nullptr;
  std::size_t size_ = 0;
};

} // namespace vtr::time
