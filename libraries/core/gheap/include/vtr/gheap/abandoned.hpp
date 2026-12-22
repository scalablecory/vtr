// The heaps whose thread has exited (decision 0205 item 9), until another thread takes one
// over whole: its segments, its pages and what others have freed to them since. A heap's
// address does not change with its thread, so a free that is under way when the heap changes
// hands needs to know nothing of it: it goes on the page's remote list, for whoever owns the
// heap when it looks.
//
// What one thread wrote to its heap the next one sees: push releases the lock pop acquires.
#pragma once

#include <vtr/gheap/spin_lock.hpp>

namespace vtr::gheap {

// First in, first out, so that repeated visits reach every one. `Node` has a member
// `Node* next_abandoned`, the list's alone while the node is on it. Any thread.
template <class Sync, class Node>
class abandoned_list {
public:
  constexpr abandoned_list() noexcept = default;
  abandoned_list(const abandoned_list&) = delete;
  abandoned_list& operator=(const abandoned_list&) = delete;

  // Gives up a node nobody else uses.
  void push(Node& one) noexcept {
    const lock_guard hold(lock_);
    one.next_abandoned = nullptr;
    (last_ != nullptr ? last_->next_abandoned : first_) = &one;
    last_ = &one;
  }
  // The caller's own from now on; nullptr when there is none.
  [[nodiscard]] Node* pop() noexcept {
    const lock_guard hold(lock_);
    Node* const one = first_;
    if (one == nullptr)
      return nullptr;
    first_ = one->next_abandoned;
    if (first_ == nullptr)
      last_ = nullptr;
    return one;
  }

  // Holds the list still, for system_heap::before_fork only.
  void lock() noexcept { lock_.lock(); }
  void unlock() noexcept { lock_.unlock(); }

private:
  [[no_unique_address]] spin_lock<Sync> lock_;
  Node* first_ = nullptr;
  Node* last_ = nullptr;
};

} // namespace vtr::gheap
