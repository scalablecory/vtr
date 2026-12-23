// When an idle source writes its one-shot timer's register. In a guest the write leaves for
// the hypervisor, and the next deadline is mostly a timeout that moves later with every
// request, so an earlier tick that is still to come stays armed: it wakes the core once too
// early, and the loop arms the next. A timer is never late for it.
//
// For x86_64::idle_source and another idle source whose timer interrupts on timer_vector.
// Ticks are the timer's own; one source at a time on a core. `armed` is the core's
// detail::core_block::timer_armed: the tick the register was last given, or 0 once the
// timer's interrupt was taken, which its handler stores. The core's loop and that handler
// write it and no other core does, so it is volatile and not atomic.
#pragma once

#include <cstdint>

namespace vtr::x86_64 {

// Has the register hold a tick after `now` and at or before `target` (which is after
// `now`), writing it through `write(tick)` only if it does not. Interrupts may be on.
// `write` is a compiler barrier, as cpu::wrmsr is.
template <class Write>
inline void arm_by(volatile std::uint64_t& armed, std::uint64_t target, std::uint64_t now,
                   Write write) noexcept {
  const std::uint64_t held = armed;
  if (held > now && held <= target)
    return;
  // The store first. The shot may be taken as soon as the register is written, and its
  // handler stores 0: a store after that would call a taken shot armed, and the core could
  // halt with nothing to wake it. An older shot taken between the two only costs a write
  // more. The compiler keeps the order, and a core sees its own stores in order.
  armed = target;
  write(target);
}

// With interrupts off, after arm_by: whether the shot was taken or its tick has passed, so
// that nothing would end a halt.
inline bool shot_spent(const volatile std::uint64_t& armed, std::uint64_t now) noexcept {
  return armed <= now; // 0, a taken shot, included
}

} // namespace vtr::x86_64
