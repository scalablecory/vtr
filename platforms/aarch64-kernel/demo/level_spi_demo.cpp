// A level-sensitive interrupt of the GIC taken again and again by a task that only waits, over
// aarch64's own source: the alarm of the PL031 clock on QEMU's virt, which stays asserted until
// it is cleared. The interrupt handler masks the SPI, so each alarm after the first arrives only
// if the wait has unmasked it (decision 0237); without that the demo gives up after a second.
// QEMU raises an alarm set to the present second at once. The first comes before any wait, so
// the first wait may take one interrupt more, with nothing new to serve: the number of
// interrupts is printed, not checked.
#include <cstdint>
#include <optional>
#include <vtr/aarch64/aarch64.hpp>
#include <vtr/arm/pl031.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/platform/platform.hpp>

using namespace vtr;
using platform::print;

namespace {

// The PL031's alarm (DDI 0224 3.3), which the driver leaves to the firmware.
struct match : regs::reg<0x004, std::uint32_t, regs::access::rw> {};       // RTCMR
struct alarm_on : regs::reg<0x010, std::uint32_t, regs::access::rw> {};    // RTCIMSC
struct alarm_state : regs::reg<0x018, std::uint32_t, regs::access::ro> {}; // RTCMIS
struct alarm_clear : regs::reg<0x01c, std::uint32_t, regs::access::wo> {}; // RTCICR
using registers = regs::block<regs::mmio_bus<>>;

constexpr unsigned line = 3;
constexpr int alarms = 4;

int rang = 0;

// Sets the alarm to the present second, again if that second passed meanwhile.
void set_alarm(registers& rtc) {
  std::uint32_t now = 0;
  do {
    now = rtc.read<arm::pl031::dr>().raw();
    rtc.write<match>(now);
  } while (rtc.read<arm::pl031::dr>().raw() != now);
}

task<void> ring(registers& rtc, aarch64::interrupt_source& raised, io::cancel_token stop) {
  rtc.write<alarm_on>(1u);
  for (int i = 0; i < alarms; ++i) {
    set_alarm(rtc);
    if (!co_await raised.wait(line, stop))
      break;
    if (rtc.read<alarm_state>().raw() == 1)
      ++rang;
    rtc.write<alarm_clear>(1u);
  }
  rtc.write<alarm_on>(0u);
}

task<void> give_up(exec::executor& ex, io::cancel_token stop) {
  (void)co_await ex.sleep_for(time::seconds(1), stop);
}

task<void> app(exec::executor& ex, registers& rtc, aarch64::interrupt_source& raised) {
  io::cancel_source over;
  co_await exec::when_any(over, ring(rtc, raised, over.token()), give_up(ex, over.token()));
}

} // namespace

int vtr::platform::app_main() noexcept {
  std::optional<devicetree::node> node;
  tree().each_compatible("arm,pl031", [&](const devicetree::node& found) {
    node = found;
    return false;
  });
  const auto at = node ? tree().cpu_reg(*node, 0) : std::nullopt;
  const auto spec = node ? tree().interrupt(*node, 0) : std::nullopt;
  if (!at || !spec || spec->count != 3 || !map_mmio(phys_addr{at->address}, 0x1000)) {
    print("level spi demo: no PL031 in the tree\n");
    return 1;
  }
  const auto spi = aarch64::gic::decode_spi(spec->cells[0], spec->cells[1], spec->cells[2]);

  platform::clock clock;
  exec::executor ex{time::clock_ref(clock)};
  aarch64::interrupt_source raised(ex);
  aarch64::set_interrupt_sink(&raised);
  if (spi.edge || !aarch64::bind_level_spi(raised, spi.id, line)) {
    print("level spi demo: SPI %u cannot be bound\n", spi.id);
    return 1;
  }
  registers rtc{regs::mmio_bus<>(at->address)};
  platform::idle_source idle;
  exec::run(ex, app(ex, rtc, raised), idle, raised);
  aarch64::set_interrupt_sink(nullptr);
  print("level spi demo: %d of %d alarms, %llu interrupts\n", rang, alarms,
        static_cast<unsigned long long>(interrupts_taken().device));
  return rang == alarms ? 0 : 1;
}
