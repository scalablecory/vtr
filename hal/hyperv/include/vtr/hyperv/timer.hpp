// Synthetic timers, and the event source an executor sleeps on with one. From the TLFS,
// "Timers", "Synthetic Timers".
//
// An image that uses idle_source also boots on a virtual CPU without the x2APIC or the
// TSC-deadline timer: the object that holds it defines hal/x86_64's
// vtr_local_apic_fallback (vtr/x86_64/local_apic.hpp).
#pragma once

#include <cstdint>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/access.hpp>
#include <vtr/hyperv/features.hpp>
#include <vtr/hyperv/reference_time.hpp>
#include <vtr/hyperv/synic.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/time/time.hpp>
#include <vtr/x86_64/deadline.hpp>

namespace vtr::hyperv {

// The count that expires a one-shot timer at the first reference tick at or after `deadline`:
// at least 1, as 0 stops the timer.
constexpr std::uint64_t timer_count(time::instant deadline) noexcept {
  if (deadline.ns <= reference_tick_ns)
    return 1;
  const auto ns = static_cast<std::uint64_t>(deadline.ns);
  constexpr auto tick = static_cast<std::uint64_t>(reference_tick_ns);
  return ns / tick + (ns % tick != 0 ? 1 : 0);
}

// The interrupt source whose slot the timer's messages use when it cannot assert a vector
// itself. 0 is the hypervisor's own and VMBus takes 2 by convention.
inline constexpr unsigned timer_source = 1;

// This virtual processor's first synthetic timer, one-shot. Arming is one register write.
template <partition_access Access = msr_access>
class basic_one_shot_timer {
public:
  // Expires with interrupt `vector` where the hypervisor offers that (features::
  // direct_timers), else with a message to `timer_source`, which the caller has enabled.
  // Throws: `invalid_argument` (`unsupported`) without synthetic timers.
  basic_one_shot_timer(const features& offered, std::uint8_t vector, Access access = {})
      : access_(access) {
    offered.require(privilege::synthetic_timers);
    disarm();
    // Not enabled: writing a count enables it (auto_enable), and expiring disables it.
    access_.write(reg::timer0_config,
                  auto_enable | (offered.direct_timers ? direct | std::uint64_t{vector} << 4
                                                       : std::uint64_t{timer_source} << 16));
  }
  ~basic_one_shot_timer() { disarm(); }
  basic_one_shot_timer(const basic_one_shot_timer&) = delete;
  basic_one_shot_timer& operator=(const basic_one_shot_timer&) = delete;

  // Expires once, when the reference time reaches `count` (timer_count); at once if it has.
  // Replaces what was armed. An interrupt or message already sent stays sent.
  void arm(std::uint64_t count) noexcept { access_.write(reg::timer0_count, count); }

  // Has it expire at `deadline` or before, and after `now` (reference ticks): writes the
  // count only if the one it holds, `armed`, would not do (vtr/x86_64/deadline.hpp).
  void arm_by(volatile std::uint64_t& armed, time::instant deadline, std::uint64_t now) noexcept {
    const std::uint64_t count = timer_count(deadline);
    x86_64::arm_by(armed, count > now ? count : now + 1, now,
                   [this](std::uint64_t target) { arm(target); });
  }

private:
  static constexpr std::uint64_t auto_enable = 1u << 3, direct = 1u << 12;
  void disarm() noexcept {
    access_.write(reg::timer0_config, 0);
    access_.write(reg::timer0_count, 0);
  }
  [[no_unique_address]] Access access_;
};
using one_shot_timer = basic_one_shot_timer<>;

// The blocking event source of an executor whose clock is reference_clock: the timer counts
// by that clock. One per core, made on it, with x86_64::timer_vector as its interrupt and
// that core's interrupt sink (x86_64::set_interrupt_sink) as its device interrupts.
// Only in an image (halting is privileged).
//
// A write of the timer's count leaves the guest, so an earlier expiry stays armed while the
// deadline only moves later. It wakes the core once too early, never late.
class idle_source {
public:
  // `clock` is the executor's. `controller` is this core's; the object owns its timer_source.
  // Both must outlive the object.
  // Throws: `invalid_argument` (`unsupported`) without synthetic timers.
  idle_source(const features& offered, const reference_clock& clock, synic& controller);
  ~idle_source();
  idle_source(const idle_source&) = delete;
  idle_source& operator=(const idle_source&) = delete;

  bool poll() noexcept { return false; }
  // Halts until an interrupt, with the timer armed for `deadline` or before. Returns at once
  // if a device interrupt is already pending. May return early: the loop looks at its clock
  // again.
  void wait(time::instant deadline) noexcept;
  // Whether expiries come as messages, for lack of direct timers.
  [[nodiscard]] bool uses_messages() const noexcept { return messages_; }

private:
  const reference_clock* clock_;
  synic* controller_;
  bool messages_;
  one_shot_timer timer_;
};
static_assert(io::blocking_event_source<idle_source>);

} // namespace vtr::hyperv
