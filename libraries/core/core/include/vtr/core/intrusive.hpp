// Intrusive containers. No allocation; nodes are embedded in the objects they link.
// Single-core: no synchronization. An object must be unlinked before it is destroyed, by its
// owner or by `auto_unlink_hook`.
//
// The links are an object's place, not its value: a copy of a linked object is in no list,
// and assigning to an object leaves it where it is.
#pragma once

#include <cstddef>
#include <iterator>
#include <vtr/core/panic.hpp>

namespace vtr {

// Doubly linked list hook.
struct list_hook {
  list_hook* prev = nullptr;
  list_hook* next = nullptr;
  constexpr list_hook() noexcept = default;
  constexpr list_hook(const list_hook&) noexcept {}
  constexpr list_hook& operator=(const list_hook&) noexcept { return *this; }
  [[nodiscard]] bool linked() const noexcept { return next != nullptr; }
};

// A hook that leaves its list when it is destroyed, for objects that may end while they are
// in one. It is a list_hook, so an `intrusive_list<T>` takes a T with either.
struct auto_unlink_hook : list_hook {
  constexpr auto_unlink_hook() noexcept = default;
  auto_unlink_hook(const auto_unlink_hook&) noexcept = default;
  auto_unlink_hook& operator=(const auto_unlink_hook&) noexcept = default;
  ~auto_unlink_hook() {
    if (!linked())
      return;
    prev->next = next;
    next->prev = prev;
  }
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
  // Puts `added` right before `at`, an element of this list: the way to keep one in order.
  static void insert(T& at, T& added) noexcept {
    Hook* after = &static_cast<Hook&>(at);
    Hook* h = &static_cast<Hook&>(added);
    VTR_ASSERT(after->linked());
    VTR_ASSERT(!h->linked()); // so it is not `at` itself either
    h->prev = after->prev;
    h->next = after;
    after->prev->next = h;
    after->prev = h;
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
  T& back() noexcept {
    VTR_ASSERT(!empty());
    return static_cast<T&>(*static_cast<Hook*>(head_.prev));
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

  // Walks the elements from front to back: `for (session& s : list)`. As with for_each, the
  // current element may leave the list (and be destroyed) before the next step, and no other:
  // an iterator already knows the next element, and a next one that left is asserted, but
  // not one that was destroyed as well. One pushed behind the last while that is the current
  // one is not visited; one that each step pushes back again is met again, for ever.
  template <class Value>
  class basic_iterator {
  public:
    using value_type = T;
    using difference_type = std::ptrdiff_t;
    using reference = Value&;
    using pointer = Value*;
    using iterator_category = std::forward_iterator_tag;
    basic_iterator() noexcept = default;
    Value& operator*() const noexcept { return static_cast<Value&>(*static_cast<Hook*>(at_)); }
    Value* operator->() const noexcept { return &**this; }
    basic_iterator& operator++() noexcept {
      at_ = after_;
      VTR_ASSERT(at_->linked()); // or the loop's body took out the next element
      after_ = at_->next;
      return *this;
    }
    basic_iterator operator++(int) noexcept {
      basic_iterator before = *this;
      ++*this;
      return before;
    }
    friend bool operator==(const basic_iterator& a, const basic_iterator& b) noexcept {
      return a.at_ == b.at_;
    }

  private:
    friend intrusive_list;
    explicit basic_iterator(list_hook* at) noexcept : at_(at), after_(at->next) {}
    list_hook* at_ = nullptr;
    list_hook* after_ = nullptr; // read when at_ was reached
  };
  using iterator = basic_iterator<T>;
  using const_iterator = basic_iterator<const T>;
  [[nodiscard]] iterator begin() noexcept { return iterator(head_.next); }
  [[nodiscard]] iterator end() noexcept { return iterator(&head_); }
  [[nodiscard]] const_iterator begin() const noexcept { return const_iterator(head_.next); }
  [[nodiscard]] const_iterator end() const noexcept {
    return const_iterator(const_cast<Hook*>(&head_)); // only compared, never written through
  }

private:
  Hook head_;
};

// Singly linked FIFO hook.
// The last element of a queue points here rather than at null, so whether an element is
// queued is a field read: next_in_queue is null exactly when it is in no queue.
struct queue_hook {
  queue_hook* next_in_queue = nullptr;
  constexpr queue_hook() noexcept = default;
  constexpr queue_hook(const queue_hook&) noexcept {}
  constexpr queue_hook& operator=(const queue_hook&) noexcept { return *this; }
  [[nodiscard]] bool queued() const noexcept { return next_in_queue != nullptr; }
};
namespace detail {
inline constinit queue_hook queue_end_node{}; // never written: only its address is used
}

// First in, first out, of T, where T derives from queue_hook. It is empty when it is
// destroyed, or it panics: its elements would go on saying that they are queued. It moves
// (the elements go to the new one) and is not copied.
template <class T, class Hook = queue_hook>
class intrusive_queue {
public:
  constexpr intrusive_queue() noexcept = default;
  constexpr intrusive_queue(intrusive_queue&& from) noexcept
      : head_(from.head_), tail_(from.tail_) {
    from.head_ = from.tail_ = nullptr;
  }
  intrusive_queue& operator=(intrusive_queue&&) = delete;
  constexpr ~intrusive_queue() { VTR_ASSERT(empty()); }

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
  [[nodiscard]] intrusive_queue take() noexcept { return static_cast<intrusive_queue&&>(*this); }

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
