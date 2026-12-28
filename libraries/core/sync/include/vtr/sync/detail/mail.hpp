// What a mailbox shares with its senders (decision 0283): the ring, the sleep of the one
// that receives, the wait of those that find it full, and the count of who still holds it. It
// is one block of memory that goes with the last holder, so a sender may outlive its box.
//
// The atomics are a policy, `A`, as in rings.hpp; a test runs this code under a model.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/sync/detail/threads.hpp>
#include <vtr/sync/rings.hpp>
#include <vtr/sync/sync.hpp>

namespace vtr::sync::detail {

struct thread_atomics : std_atomics {
  using waiting = wait_in_work;
  static const void* thread() noexcept { return this_thread(); }
  template <class V>
  static void wait(const std::atomic<V>& what, V old) noexcept {
    what.wait(old, std::memory_order_acquire);
  }
  template <class V>
  static void notify_all(std::atomic<V>& what) noexcept {
    what.notify_all();
  }
};

// What a thread threw, on its way to `receive`. Made before the thread, so that there is
// always one.
struct fault {
  std::exception_ptr why;
  std::size_t after = 0; // the number of values that were pushed before it
  fault* next = nullptr;
};

template <class T, std::size_t N, class Bell, class A = thread_atomics>
class mail {
  using word = typename A::template atomic<std::uint32_t>;

public:
  // --- any thread that holds a sender
  send_outcome try_send(T& value) noexcept {
    if (gone())
      return send_outcome::closed;
    if (!ring_.try_push(value))
      return send_outcome::full;
    if (flag_.should_ring())
      ring_bell();
    return send_outcome::sent;
  }
  bool send(T& value) noexcept {
    const send_outcome outcome = try_send(value);
    return outcome == send_outcome::full ? send_when_room(value) : outcome == send_outcome::sent;
  }
  [[nodiscard]] bool gone() const noexcept {
    return (ringing_.load(std::memory_order_acquire) & 1) != 0;
  }
  // The last one always rings, also when nobody sleeps in receive(): see can_ring().
  void sender_ends() noexcept {
    if (senders_.fetch_sub(1, std::memory_order_acq_rel) == 1)
      ring_bell();
    let_go();
  }
  // Before the end of the sender that the failed thread is.
  void fail(fault& what) noexcept {
    what.after = ring_.pushed();
    fault* first = faults_.load(std::memory_order_relaxed);
    do
      what.next = first;
    while (!faults_.compare_exchange_weak(first, &what, std::memory_order_acq_rel));
    if (flag_.should_ring())
      ring_bell();
  }
  void let_go() noexcept {
    if (holders_.fetch_sub(1, std::memory_order_acq_rel) == 1)
      delete this;
  }

  // --- the loop's thread
  void opens(Bell& bell) noexcept {
    bell_ = &bell;
    home_ = A::thread();
  }
  [[nodiscard]] bool at_home() const noexcept { return A::thread() == home_; }
  void sender_begins() noexcept {
    had_sender_ = true;
    heard_end_ = false;
    holders_.fetch_add(1, std::memory_order_relaxed);
    senders_.fetch_add(1, std::memory_order_relaxed);
  }
  bool take(std::optional<T>& into) noexcept {
    if (ring_.drain([&](T&& value) noexcept { into.emplace(std::move(value)); }, 1) == 0)
      return false;
    if (owed_) [[unlikely]] {
      owed_ = false;
      bell_->ring();
    }
    return true;
  }
  // The next failure, when all values that were sent before it have been taken.
  [[nodiscard]] bool fault_due() noexcept {
    sort_in();
    return due_ != nullptr && static_cast<std::ptrdiff_t>(ring_.taken() - due_->after) >= 0;
  }
  // It, or any one that is left once the box takes nothing more; the caller's then.
  fault* take_fault() noexcept {
    sort_in();
    return due_ == nullptr ? nullptr : std::exchange(due_, due_->next);
  }
  // Whether a ring can still bring something: not when heard() ran after the last sender had
  // gone. One that is still on its way then has nothing to tell.
  [[nodiscard]] bool can_ring() const noexcept { return !heard_end_; }
  // Whether there is something to receive now: a value, a failure, or the end. The end is
  // looked at first, since what came before it is then found.
  [[nodiscard]] bool something() noexcept {
    const bool ended = had_sender_ && !has_senders();
    return ended || !ring_.empty() || fault_due();
  }
  // True when there is something to receive: do not sleep.
  [[nodiscard]] bool sleep() noexcept {
    flag_.prepare_sleep();
    if (!something())
      return false;
    flag_.awake();
    return true;
  }
  void awake() noexcept { flag_.awake(); }
  // The bell rang. Before the one that receives is looked at. True when a job that nobody can
  // stop has begun to wait for room, since the last take.
  bool heard() noexcept {
    heard_end_ = !has_senders();
    // Taken at each ring, so that it does not stay for a job that comes later.
    const bool unstoppable = never_asked_.load(std::memory_order_relaxed) &&
                             never_asked_.exchange(false, std::memory_order_relaxed);
    if (stuck_.load(std::memory_order_acquire) == 0)
      return false;
    if (ring_.full()) {
      owed_ = true; // the next take rings
      return unstoppable;
    }
    let_in();
    return false;
  }
  // Somebody has waited for room since heard(), and nothing was taken.
  [[nodiscard]] bool still_full() const noexcept { return owed_; }
  // After this no thread uses the bell, and nobody waits for room.
  void close() noexcept {
    std::uint32_t now = ringing_.fetch_or(1, std::memory_order_acq_rel) | 1;
    while (now != 1) {
      A::wait(ringing_, now);
      now = ringing_.load(std::memory_order_acquire);
    }
    let_in();
  }
  // Destroys what nobody received, on this thread.
  void drop_values() noexcept {
    ring_.drain([](T&&) noexcept {});
  }

private:
  // Out of line: a send that finds room has none of it.
  [[gnu::noinline]] bool send_when_room(T& value) noexcept {
    if (at_home())
      vtr::panic("sender::send waits for the loop that it runs on: the mailbox is full, and only "
                 "this thread empties it. Use try_send here, or a sync::channel between tasks");
    // Whoever stops this thread's work moves room_, as whoever makes room does.
    const typename A::waiting waiting(
        this, [](void* me) noexcept { static_cast<mail*>(me)->move_room(); });
    for (;;) {
      const std::uint32_t before = room_.load(std::memory_order_acquire);
      if (waiting.asked_to_stop())
        return false;
      stuck_.store(1, std::memory_order_release);
      const send_outcome outcome = try_send(value); // room that was made before is found here
      if (outcome != send_outcome::full)
        return outcome == send_outcome::sent;
      if (waiting.never_asked())
        never_asked_.store(true, std::memory_order_relaxed); // the next line's ring takes it
      ring_bell(); // the loop then knows that somebody waits
      A::wait(room_, before);
    }
  }
  [[nodiscard]] bool has_senders() const noexcept {
    return senders_.load(std::memory_order_acquire) != 0;
  }
  void ring_bell() noexcept {
    if ((ringing_.fetch_add(2, std::memory_order_acquire) & 1) == 0)
      bell_->ring(); // the box waits for the next line before its bell goes
    if (ringing_.fetch_sub(2, std::memory_order_release) == 3)
      A::notify_all(ringing_);
  }
  void let_in() noexcept {
    stuck_.store(0, std::memory_order_relaxed);
    move_room();
  }
  void move_room() noexcept {
    room_.fetch_add(1, std::memory_order_release);
    A::notify_all(room_);
  }
  // Moves the failures that have come into due_, by their places.
  void sort_in() noexcept {
    if (faults_.load(std::memory_order_relaxed) == nullptr) [[likely]]
      return;
    fault* come = faults_.exchange(nullptr, std::memory_order_acquire);
    while (come != nullptr) {
      fault* one = std::exchange(come, come->next);
      fault** at = &due_;
      while (*at != nullptr && static_cast<std::ptrdiff_t>((*at)->after - one->after) < 0)
        at = &(*at)->next;
      one->next = std::exchange(*at, one);
    }
  }

  mpsc_ring<T, N, A> ring_;
  Bell* bell_ = nullptr;       // the box's, until close()
  const void* home_ = nullptr; // the loop's thread
  wake_flag<A> flag_;          // the one that receives sleeps
  word holders_{1};            // the box and each sender
  word senders_{0};
  word ringing_{0}; // 1: the box has gone; and 2 for each thread that rings now
  word stuck_{0};   // somebody waits for room
  word room_{0};    // moves when there may be some
  typename A::template atomic<fault*> faults_{nullptr}; // that the loop has not seen
  // The loop's own.
  fault* due_ = nullptr; // those that it has, by their places
  bool had_sender_ = false;
  bool heard_end_ = true; // no sender is left, and the bell has told so; true before the first
  bool owed_ = false;     // somebody waits for room, and there was none: the next take rings
  // The senders' again: one of those that wait for room cannot be stopped. Only a line for a
  // person depends on it, so it is no word of the policy, whose schedules a model would have
  // to try. It is here because there is room for it.
  std::atomic<bool> never_asked_{false};
};

} // namespace vtr::sync::detail
