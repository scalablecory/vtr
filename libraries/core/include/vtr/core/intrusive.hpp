// Intrusive containers. No allocation; nodes are embedded in the objects they link.
// Single-core: no synchronization. An object must be unlinked before it is destroyed.
#pragma once

#include <cstddef>
#include <vtr/core/panic.hpp>

namespace vtr {

// Doubly linked list hook.
struct list_hook {
  list_hook* prev = nullptr;
  list_hook* next = nullptr;
  [[nodiscard]] bool linked() const noexcept { return next != nullptr; }
};

// Circular doubly linked list of T, where T derives from list_hook (possibly via a tag base).
template <class T, class Hook = list_hook>
class intrusive_list {
public:
  intrusive_list() noexcept { head_.prev = head_.next = &head_; }
  intrusive_list(const intrusive_list&) = delete;
  intrusive_list& operator=(const intrusive_list&) = delete;
  ~intrusive_list() { VTR_ASSERT(empty()); }

  [[nodiscard]] bool empty() const noexcept { return head_.next == &head_; }

  void push_back(T& v) noexcept {
    Hook* h = &static_cast<Hook&>(v);
    VTR_ASSERT(!h->linked());
    h->prev = head_.prev;
    h->next = &head_;
    head_.prev->next = h;
    head_.prev = h;
  }
  void push_front(T& v) noexcept {
    Hook* h = &static_cast<Hook&>(v);
    VTR_ASSERT(!h->linked());
    h->next = head_.next;
    h->prev = &head_;
    head_.next->prev = h;
    head_.next = h;
  }
  static void erase(T& v) noexcept {
    Hook* h = &static_cast<Hook&>(v);
    VTR_ASSERT(h->linked());
    h->prev->next = h->next;
    h->next->prev = h->prev;
    h->prev = h->next = nullptr;
  }
  T& front() noexcept {
    VTR_ASSERT(!empty());
    return static_cast<T&>(*static_cast<Hook*>(head_.next));
  }
  T* pop_front() noexcept {
    if (empty())
      return nullptr;
    T& v = front();
    erase(v);
    return &v;
  }
  std::size_t size() const noexcept {
    std::size_t n = 0;
    for (auto* h = head_.next; h != &head_; h = h->next)
      ++n;
    return n;
  }
  // Calls f(T&) for every element; f must not unlink elements other than the current one.
  template <class F>
  void for_each(F&& f) {
    for (auto* h = head_.next; h != &head_;) {
      auto* n = h->next;
      f(static_cast<T&>(*static_cast<Hook*>(h)));
      h = n;
    }
  }

private:
  Hook head_;
};

// Singly linked FIFO hook.
// The last element of a queue points here rather than at null, so whether an element is
// queued is a field read: next_in_queue is null exactly when it is in no queue.
struct queue_hook {
  queue_hook* next_in_queue = nullptr;
  [[nodiscard]] bool queued() const noexcept { return next_in_queue != nullptr; }
};
namespace detail {
inline constinit queue_hook queue_end_node{}; // never written: only its address is used
}

template <class T, class Hook = queue_hook>
class intrusive_queue {
public:
  [[nodiscard]] bool empty() const noexcept { return head_ == nullptr; }
  void push(T& v) noexcept {
    Hook* h = &static_cast<Hook&>(v);
    VTR_ASSERT(!h->queued()); // in a queue already: relinking it would cut that queue
    h->next_in_queue = end();
    if (tail_)
      tail_->next_in_queue = h;
    else
      head_ = h;
    tail_ = h;
  }
  T* pop() noexcept {
    Hook* h = head_;
    if (!h)
      return nullptr;
    head_ = next(h);
    if (!head_)
      tail_ = nullptr;
    h->next_in_queue = nullptr;
    return &static_cast<T&>(*h);
  }
  // Unlinks `v` if it is queued: O(n), for the rare path (an element whose owner is
  // destroyed while it waits). False if it was not in the queue.
  bool remove(T& v) noexcept {
    Hook* target = &static_cast<Hook&>(v);
    if (!target->queued())
      return false;
    Hook* prev = nullptr;
    for (Hook* h = head_; h; prev = h, h = next(h)) {
      if (h != target)
        continue;
      if (prev)
        prev->next_in_queue = h->next_in_queue; // the end marker too
      else
        head_ = next(h);
      if (tail_ == h)
        tail_ = prev;
      h->next_in_queue = nullptr;
      return true;
    }
    return false;
  }
  // Moves all elements out (for draining a snapshot while new ones may be pushed).
  intrusive_queue take() noexcept {
    intrusive_queue q;
    q.head_ = head_;
    q.tail_ = tail_;
    head_ = tail_ = nullptr;
    return q;
  }

private:
  static queue_hook* end() noexcept { return &detail::queue_end_node; }
  static Hook* next(Hook* h) noexcept {
    queue_hook* n = h->next_in_queue;
    return n == end() ? nullptr : static_cast<Hook*>(n);
  }
  Hook* head_ = nullptr;
  Hook* tail_ = nullptr;
};

} // namespace vtr
