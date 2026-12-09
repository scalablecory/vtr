// Arm CMSDK APB timer (DDI 0479 section 4.4), over a regs bus: a 32-bit down-counter that
// reloads from RELOAD when it passes zero and then raises its interrupt (if enabled). The
// MPS2 boards' time base and deadline timer.
#pragma once

#include <cstdint>
#include <vtr/regs/regs.hpp>

namespace vtr::cortex_m::cmsdk_timer {

struct ctrl : regs::reg<0x000, std::uint32_t, regs::access::rw> {};
using enable = regs::field<ctrl, 0, 1>;
using interrupt_enable = regs::field<ctrl, 3, 1>;
struct current : regs::reg<0x004, std::uint32_t, regs::access::rw> {}; // VALUE
struct reload : regs::reg<0x008, std::uint32_t, regs::access::rw> {};
// Read: the interrupt is pending; write 1: clear it.
struct intstatus : regs::reg<0x00c, std::uint32_t, regs::access::rw> {};
using pending = regs::field<intstatus, 0, 1>;

template <regs::bus B>
class timer {
public:
  explicit timer(B bus) noexcept : r_(bus) {}
  // Counts down from `first`, then from `period` after each pass through zero, raising
  // the interrupt at each pass if `interrupt`.
  void start(std::uint32_t first, std::uint32_t period, bool interrupt) noexcept {
    r_.template write<ctrl>(0);
    r_.template write<reload>(period);
    r_.template write<current>(first);
    r_.template write<intstatus>(1);
    r_.template modify<ctrl>([&](auto& v) {
      v.template set<enable>(1).template set<interrupt_enable>(interrupt ? 1u : 0u);
    });
  }
  void stop() noexcept {
    r_.template write<ctrl>(0);
    r_.template write<intstatus>(1);
  }
  [[nodiscard]] std::uint32_t count() noexcept { return r_.template read<current>().raw(); }
  [[nodiscard]] bool passed_zero() noexcept { return r_.template get<pending>() != 0; }
  void clear() noexcept { r_.template write<intstatus>(1); }

private:
  regs::block<B> r_;
};

// Ticks elapsed on a free-running counter (start and period 0xffffffff) that has passed
// zero `wraps` times by the interrupt handler's count: `count` is the counter, and
// `uncounted` whether a pass the handler has not yet counted was pending when read after
// `count`. A pending pass with the counter still high happened before the read; with the
// counter low, the counter was read just before it (DDI 0479: the counter reloads at
// zero, so after a pass it is near the top).
constexpr std::uint64_t elapsed(std::uint64_t wraps, std::uint32_t count, bool uncounted) noexcept {
  if (uncounted && count >= 0x80000000u)
    ++wraps;
  return (wraps << 32) + (0xffffffffu - count);
}

} // namespace vtr::cortex_m::cmsdk_timer
