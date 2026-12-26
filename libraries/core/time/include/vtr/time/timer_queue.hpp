// A timer_heap that knows what it holds (decision 0252 item 18): the same list in the same
// memory, whose calls take and give a T.
//
//   struct pot : time::timer_node { const char* what; };
//   time::timer_queue<pot> stove;
//
// timer_heap.hpp has the contract: a T stays where it is, is taken out before it is
// destroyed, and one core or thread uses the queue. Two that are due at the same moment
// come out in either order.
#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vtr/core/panic.hpp>
#include <vtr/time/time.hpp>
#include <vtr/time/timer_heap.hpp>

namespace vtr::time {

// T derives from timer_node, publicly and once. The class that has the queue as a member may
// come before T's definition.
template <class T>
class timer_queue {
public:
  [[nodiscard]] bool empty() const noexcept { return heap_.empty(); }
  [[nodiscard]] std::size_t size() const noexcept { return heap_.size(); }

  // When the first is due, or instant::max() if empty.
  [[nodiscard]] instant next() const noexcept { return heap_.next(); }

  // The one that is due first, which stays in; nullptr if empty.
  [[nodiscard]] T* first() const noexcept { return known(heap_.first()); }

  // Puts in one that is in no queue, to be due at its `when`.
  void insert(T& entry) noexcept { heap_.insert(node(entry)); }

  // Takes out one that is in this queue.
  void erase(T& entry) noexcept { heap_.erase(node(entry)); }

  // Has one that is in this queue due at another time.
  void move(T& entry, instant to) noexcept {
    heap_.erase(node(entry));
    entry.when = to;
    heap_.insert(node(entry));
  }

  // Takes out and gives the first if it is due at `now`, else nullptr.
  T* pop_expired(instant now) noexcept { return known(heap_.pop_expired(now)); }

  // Has the entry due again `every` so often, more than zero, counted from its `when`: at the
  // first of those moments after `now`, and in any case after `when`. Those that are over
  // already are left out, so a program that was held up does not catch up, and keeps in step.
  // The entry was just taken out, or is still in:
  //   while (lamp* light = due.pop_expired(now)) { due.repeat(*light, 1_s, now); ... }
  void repeat(T& entry, duration every, instant now) noexcept {
    VTR_ASSERT(every > duration::zero());
    timer_node& n = node(entry);
    instant again = n.when + every;
    if (now > n.when) { // unsigned, so that the whole range of an instant fits
      const std::uint64_t over =
          static_cast<std::uint64_t>(now.ns) - static_cast<std::uint64_t>(n.when.ns);
      const auto since_a_turn =
          static_cast<std::int64_t>(over % static_cast<std::uint64_t>(every.ns));
      again = now + (every - nanoseconds(since_a_turn));
    }
    if (n.armed())
      heap_.erase(n);
    n.when = again;
    heap_.insert(n);
  }

private:
  static timer_node& node(T& entry) noexcept {
    static_assert(std::is_base_of_v<timer_node, T>, "what a timer_queue holds is a timer_node");
    return entry;
  }
  // Only a T was put in.
  static T* known(timer_node* n) noexcept { return static_cast<T*>(n); }

  timer_heap heap_;
};

} // namespace vtr::time
