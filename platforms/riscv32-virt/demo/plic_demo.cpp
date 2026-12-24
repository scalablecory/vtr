// A device interrupt through the PLIC on RV32: QEMU virt's goldfish RTC raises its alarm
// on PLIC source 11, which the platform routes to a sink line. A task arms the alarm,
// waits on the line (the run loop sleeps in WFI meanwhile) and services the device, three
// times. Each wait completes the claim of the interrupt before (decision 0237).
//
// Between the first and second alarms the source stays claimed: the device is serviced,
// re-armed and asserts again while the driver sleeps, and nothing arrives until the next
// wait completes the claim; then the held alarm arrives at once. The source's
// enable bit stays set throughout (a conforming PLIC ignores a completion for a disabled
// source, review RV-2). Before routing, the threshold is left at 1 (as a boot stage might)
// and the UART's source, enabled but not routed, fires once: setup must reset the
// threshold, and the handler must complete and disable the stray source (RV-5).
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/platform/platform.hpp>

namespace {
using namespace vtr;

volatile std::uint32_t& mmio(std::uintptr_t a) noexcept {
  return *reinterpret_cast<volatile std::uint32_t*>(a);
}

// The goldfish RTC (QEMU hw/rtc/goldfish_rtc.c): nanoseconds of host time; reading
// TIME_LOW latches TIME_HIGH; writing ALARM_LOW arms the alarm at ALARM_HIGH:ALARM_LOW. The
// interrupt is level: asserted from the alarm until CLEAR_INTERRUPT.
struct goldfish_rtc {
  static constexpr std::uintptr_t time_low = 0x00, time_high = 0x04, alarm_low = 0x08,
                                  alarm_high = 0x0c, irq_enabled = 0x10, clear_interrupt = 0x1c;
  static volatile std::uint32_t& reg(std::uintptr_t o) noexcept {
    return mmio(platform::rtc_base + o);
  }
  static std::uint64_t now() noexcept {
    const std::uint32_t lo = reg(time_low);
    return std::uint64_t{reg(time_high)} << 32 | lo;
  }
  static void arm(std::uint64_t at) noexcept {
    reg(alarm_high) = static_cast<std::uint32_t>(at >> 32);
    reg(alarm_low) = static_cast<std::uint32_t>(at);
  }
};

constexpr unsigned rtc_line = platform::soft_line_count; // the first device line
std::uintptr_t enable_word() noexcept {
  return platform::plic_base + riscv::plic::enable_offset + 0x80u * platform::plic_context;
}
bool source_enabled(unsigned s) noexcept { return (mmio(enable_word()) >> s) & 1u; }

int alarms = 0;
bool late = false, held_then_delivered = false, enabled_throughout = true;
std::uint32_t device_while_held = 0;

task<void> alarm_task(exec::executor& ex, riscv::plic::interrupt_source& irq, int n) {
  goldfish_rtc::reg(goldfish_rtc::irq_enabled) = 1;
  bool held = false; // the previous round left an alarm asserting, claimed
  for (int i = 0; i < n; ++i) {
    const time::instant t0 = ex.now();
    if (!held)
      goldfish_rtc::arm(goldfish_rtc::now() + 30'000'000); // 30 ms
    if (!co_await irq.wait(rtc_line))
      co_return;
    const auto took = ex.now() - t0;
    if (held)
      held_then_delivered = took < time::milliseconds(5); // at once, on the completion
    else
      late |= took < time::milliseconds(25);
    ++alarms;
    platform::print("alarm %d after %lld ms\n", i + 1, static_cast<long long>(took.ns / 1'000'000));
    enabled_throughout &= source_enabled(platform::rtc_source);
    goldfish_rtc::reg(goldfish_rtc::clear_interrupt) = 1;
    held = i == 0;
    if (held) {
      // Serviced, but the claim is still open: the alarm asserts again in 5 ms and must
      // not arrive while this sleeps.
      goldfish_rtc::arm(goldfish_rtc::now() + 5'000'000);
      co_await ex.sleep_for(time::milliseconds(20));
      device_while_held = platform::interrupts_taken().device;
      enabled_throughout &= source_enabled(platform::rtc_source);
    }
  }
}
} // namespace

int vtr::platform::app_main() noexcept {
  platform::clock clock;
  exec::executor ex{time::clock_ref(clock)};
  riscv::plic::interrupt_source irq(ex);
  platform::interrupt_lines lines;
#ifdef VTR_DEMO_NO_SINK
  // Routed while the interrupts go to another sink: a source that fired would be held with no
  // waiter to complete it, so setup refuses, as it does with none (review RV-7).
  exec::interrupt_source other(ex);
  lines.set_sink(&other);
  static constexpr std::uint16_t early[] = {platform::rtc_source};
  platform::route_device_lines(irq, early);
#endif
  lines.set_sink(&irq);
#ifdef VTR_DEMO_OVERLAP
  // Device lines on top of the software lines would share them (review RV-7).
  static constexpr std::uint16_t overlap[] = {platform::rtc_source};
  riscv::plic::setup(irq, {platform::plic_base, platform::plic_context, overlap, 0});
#endif
  // A threshold a boot stage left at 1 would hide every priority-1 source.
  mmio(platform::plic_base + riscv::plic::context_offset + 0x1000u * platform::plic_context) = 1;
  static constexpr std::uint16_t sources[] = {platform::rtc_source};
  platform::route_device_lines(irq, sources);
  platform::print("riscv32-virt: PLIC source %u on line %u\n",
                  static_cast<unsigned>(platform::rtc_source), rtc_line);

  // A stray source: the UART's, enabled at the PLIC but not routed. Its transmitter-empty
  // interrupt (IER bit 1) asserts at once; the handler completes and disables it.
  constexpr std::uintptr_t uart_ier = 0x10000000 + 1;
  mmio(platform::plic_base + riscv::plic::priority_offset + 4u * platform::uart_source) = 1;
  mmio(enable_word()) = mmio(enable_word()) | (1u << platform::uart_source);
  *reinterpret_cast<volatile std::uint8_t*>(uart_ier) = 0x02;
  for (int spin = 0; spin < 1000 && riscv::plic::empty_claims() == 0; ++spin)
    riscv::cpu::fence();
  *reinterpret_cast<volatile std::uint8_t*>(uart_ier) = 0;
  const bool stray_disabled = !source_enabled(platform::uart_source);

  platform::idle_source idle;
  exec::run(ex, alarm_task(ex, irq, 3), idle, irq);
  const auto irqs = platform::interrupts_taken();
  const auto waits = ex.stats().idle_waits;
  platform::print("%d alarms, %u device interrupts (%u while held), %u spurious, %u empty "
                  "claims, %u idle waits\n",
                  alarms, static_cast<unsigned>(irqs.device),
                  static_cast<unsigned>(device_while_held), static_cast<unsigned>(irqs.spurious),
                  static_cast<unsigned>(riscv::plic::empty_claims()), static_cast<unsigned>(waits));
  // Each alarm one device interrupt; none while the claim was held, the held one at once
  // after it; the enable bit never cleared; the stray source claimed once and disabled;
  // the loop slept (a handful of idle waits, not a spin); none early.
  const bool ok = alarms == 3 && irqs.device == 3 && device_while_held == 1 &&
                  held_then_delivered && enabled_throughout && irqs.spurious == 0 &&
                  riscv::plic::empty_claims() == 1 && stray_disabled && !late && waits >= 3 &&
                  waits <= 32;
  platform::print("plic demo %s\n", ok ? "ok" : "FAILED");
  return ok ? 0 : 1;
}
