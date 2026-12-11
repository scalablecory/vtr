// A device interrupt through the PLIC on RV32: QEMU virt's goldfish RTC raises its alarm
// on PLIC source 11, which the platform routes to a sink line. A task arms the alarm,
// waits on the line (the run loop sleeps in WFI meanwhile), services the device and
// unmasks the line, three times. The first time it leaves the device asserting for 20 ms
// before clearing it: the source is masked while its driver has not run, so that is one
// interrupt, not a storm (on hardware; see rtc_enabled).
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/platform/platform.hpp>

namespace {
using namespace vtr;

// The goldfish RTC (QEMU hw/rtc/goldfish_rtc.c): nanoseconds of host time; reading
// TIME_LOW latches TIME_HIGH; writing ALARM_LOW arms the alarm at ALARM_HIGH:ALARM_LOW. The
// interrupt is level: asserted from the alarm until CLEAR_INTERRUPT.
struct goldfish_rtc {
  static constexpr std::uintptr_t time_low = 0x00, time_high = 0x04, alarm_low = 0x08,
                                  alarm_high = 0x0c, irq_enabled = 0x10, clear_interrupt = 0x1c;
  static volatile std::uint32_t& reg(std::uintptr_t o) noexcept {
    return *reinterpret_cast<volatile std::uint32_t*>(platform::rtc_base + o);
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
int alarms = 0;
bool late = false;
std::uint32_t device_after_first = 0;
// QEMU's PLIC does not forward a level source again while it stays asserted after the
// claim completes (a PLIC gateway does, specification 1.0.0 chapter 5), so a storm cannot
// be shown here: the demo reads the source's enable bit instead.
bool rtc_enabled() noexcept {
  const auto w = *reinterpret_cast<volatile std::uint32_t*>(
      platform::plic_base + riscv::plic::enable_offset + 0x80u * platform::plic_context);
  return (w >> platform::rtc_source) & 1u;
}
bool masked_while_asserted = false, unmasked_after = true;

task<void> alarm_task(exec::executor& ex, exec::interrupt_source& irq, int n) {
  goldfish_rtc::reg(goldfish_rtc::irq_enabled) = 1;
  for (int i = 0; i < n; ++i) {
    const std::uint64_t armed = goldfish_rtc::now();
    const time::instant t0 = ex.now();
    goldfish_rtc::arm(armed + 30'000'000); // 30 ms
    if (!co_await irq.wait(rtc_line))
      co_return;
    const auto took = ex.now() - t0;
    late |= took < time::milliseconds(25);
    ++alarms;
    platform::print("alarm %d after %lld ms\n", i + 1, static_cast<long long>(took.ns / 1'000'000));
    if (i == 0) {
      // Still asserted: masked at the PLIC, so no interrupt comes while this sleeps.
      co_await ex.sleep_for(time::milliseconds(20));
      device_after_first = platform::interrupts_taken().device;
      masked_while_asserted = !rtc_enabled();
    }
    goldfish_rtc::reg(goldfish_rtc::clear_interrupt) = 1;
    platform::enable_line(rtc_line);
    unmasked_after &= rtc_enabled();
  }
}
} // namespace

int vtr::platform::app_main() noexcept {
  platform::clock clock;
  exec::fixed_executor<8> ex{time::clock_ref(clock)};
  exec::interrupt_source irq(ex);
  platform::interrupt_lines lines;
  lines.set_sink(&irq);
  static constexpr std::uint16_t sources[] = {platform::rtc_source};
  platform::route_device_lines(sources);
  platform::print("riscv32-virt: PLIC source %u on line %u\n",
                  static_cast<unsigned>(platform::rtc_source), rtc_line);
  platform::idle_source idle;
  exec::run(ex, alarm_task(ex, irq, 3), idle, irq);
  const auto irqs = platform::interrupts_taken();
  const auto waits = ex.stats().idle_waits;
  platform::print("%d alarms, %u device interrupts (%u after the first), %u spurious, %u empty "
                  "claims, %u idle waits\n",
                  alarms, static_cast<unsigned>(irqs.device),
                  static_cast<unsigned>(device_after_first), static_cast<unsigned>(irqs.spurious),
                  static_cast<unsigned>(riscv::plic::empty_claims()), static_cast<unsigned>(waits));
  // Each alarm one device interrupt, the first still one while the device asserted for
  // 20 ms; the loop slept (a handful of idle waits, not a spin); none early.
  const bool ok = alarms == 3 && irqs.device == 3 && device_after_first == 1 &&
                  masked_while_asserted && unmasked_after && irqs.spurious == 0 &&
                  riscv::plic::empty_claims() == 0 && !late && waits >= 3 && waits <= 32;
  platform::print("plic demo %s\n", ok ? "ok" : "FAILED");
  return ok ? 0 : 1;
}
