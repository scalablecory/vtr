// Waiting for a field of a register, with a bound:
//
//   if (!wait_until(uart, flags::fifo_full, false, 5ms, clock))
//     return false; // the port is stuck
//
// It looks again and again and gives nothing else a turn: for a wait that is shorter than a
// turn of the program's loop, or for a program that has no loop. A driver on an executor
// waits with a timer instead.
#pragma once

#include <type_traits>
#include <utility>

namespace vtr::regs {

// Waits until `field` of `device` (a `block`) reads as `wanted`. False if it does not within
// `limit`, a duration of the clock's. After the limit it looks once more, so an interrupt or
// another program that took the time is not held against the device.
//
// `clock` is any object with a `now()`: vtr's `time::clock`s, or one of <chrono>'s. The bound
// is as good as the clock: one that stands still gives none.
template <class Block, class Field, class Duration, class Clock>
[[nodiscard]] bool wait_until(Block& device, Field field,
                              std::type_identity_t<typename Field::value_type> wanted,
                              Duration limit, Clock&& clock) noexcept {
  const auto start = clock.now();
  for (;;) {
    const bool late = clock.now() - start >= limit; // asked before the look, not after
    if (device.get(field) == wanted)
      return true;
    if (late)
      return false;
  }
}

} // namespace vtr::regs
