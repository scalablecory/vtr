// How much a processor core computes, for a program that shares out work, or says how full its
// machine is. Two looks give the share of the time between them:
//
//   const exec::core_use before = watch.at(loop.now());
//   ...
//   const exec::core_use now = watch.at(loop.now());
//   // (now.busy - before.busy) of (now.elapsed - before.elapsed)
//
// A core without an operating system sleeps in one place, the wait() of what its loop runs on
// (io::blocking_event_source). Whoever writes that calls around() there; net::watched_board
// (vtr/net_config/watched_board.hpp) does it for a board. An operating system tells the same two
// numbers of each of its processors.
//
// Busy is all time in which the core did not sleep: also that in which it only looked whether there
// is work, that of interrupt handlers which came meanwhile, and in a virtual machine that in which
// the host gave the processor to somebody else, which the machine does not see. The handler that
// ends a sleep belongs to the sleep. What the host itself does for the machine is in neither
// number.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <type_traits>
#include <vtr/time/time.hpp>

namespace vtr::exec {

// Of one core, since its clock began. `busy` is never more than `elapsed`.
struct core_use {
  time::duration busy{}, elapsed{};
  bool operator==(const core_use&) const = default;
};

// The count of one core, which alone calls around(), wakes() and sleeps(), and from no interrupt
// handler. It is up to the moment that is asked for, however long ago the core slept or woke.
//
// Shared: every core may ask at(), if all have one clock; it has a cache line of its own. That
// needs a processor that writes 64 bits at once, and does not compile for another. Not shared: for
// the core itself, without atomics, on any processor.
template <bool Shared>
class alignas(Shared ? 64 : alignof(std::int64_t)) basic_core_watch {
public:
  // From here on the core is awake; before the first call it counts as asleep. Of two calls in a
  // row the second does nothing, here and below.
  void wakes(time::instant now) noexcept {
    if (const std::int64_t is = read(); is < 0)
      write(now.ns - ~is);
  }
  void sleeps(time::instant now) noexcept {
    if (const std::int64_t is = read(); is >= 0)
      write(~(now.ns - is));
  }
  // Calls `wait`, in which the core sleeps. `loop` has the core's clock.
  template <class Loop, class Wait>
  void around(const Loop& loop, Wait wait) noexcept {
    sleeps(loop.now());
    wait();
    wakes(loop.now());
  }

  // `now` is of the same clock.
  [[nodiscard]] core_use at(time::instant now) const noexcept {
    const std::int64_t is = read();
    const std::int64_t busy = is < 0 ? ~is : now.ns - is;
    // Another core may have fallen asleep since `now` was read there.
    return {time::nanoseconds(std::clamp<std::int64_t>(busy, 0, now.ns)),
            time::nanoseconds(now.ns)};
  }

private:
  [[nodiscard]] std::int64_t read() const noexcept {
    // Here, so that a class template may name one that it does not use.
    static_assert(!Shared || std::atomic<std::int64_t>::is_always_lock_free,
                  "this processor does not write 64 bits at once, so no other core can read them");
    if constexpr (Shared)
      return word_.load(std::memory_order_relaxed); // it says all: nothing else goes with it
    else
      return word_;
  }
  void write(std::int64_t now) noexcept {
    if constexpr (Shared)
      word_.store(now, std::memory_order_relaxed);
    else
      word_ = now;
  }

  // One word both for whether the core sleeps and for its number, so that who reads it gets what
  // belongs together: awake, the nanoseconds that it has slept; asleep, those that it was busy,
  // each bit turned over, which is below 0.
  std::conditional_t<Shared, std::atomic<std::int64_t>, std::int64_t> word_{~std::int64_t{0}};
};
using core_watch = basic_core_watch<false>;
using shared_core_watch = basic_core_watch<true>;

} // namespace vtr::exec
