// The BCM2835-family drivers booted on QEMU raspi3b (phase 13b), every address,
// interrupt and clock taken from the device tree:
// - the system timer's channel 1 matches five times; each match is a GPU interrupt
//   through the BCM2835 controller and the BCM2836 local controller's GPU line, handed to
//   a waiting task on sink line 2, whose next wait opens it again;
// - the generic timer wakes the idle wait through the local controller's CNTV line;
// - the RNG is the platform entropy source (the A53 has no FEAT_RNG);
// - VTR_DEMO_MINI_UART: writes through the mini UART (QEMU's second serial port);
// - VTR_DEMO_RESET, VTR_DEMO_POWEROFF: the PM block resets or powers off the machine.
#include <span>
#include <vtr/bcm2835/aux_uart.hpp>
#include <vtr/bcm2835/system_timer.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/platform/platform.hpp>

namespace {
using namespace vtr;
using bus = regs::mmio_bus<>;

constexpr unsigned timer_line = 2, timer_channel = 1;
int matches = 0;

task<void> system_timer_task(platform::interrupt_source& irq, bcm2835::system_timer<bus>& st,
                             int n) {
  using compare = bcm2835::system_timer<bus>::compare;
  for (int i = 0; i < n; ++i) {
    const compare c = st.arm_after(timer_channel, 20'000); // 20 ms
    if (c == compare::refused)
      co_return;
    if (c == compare::passed) { // the time came before the compare landed: no interrupt
      platform::print("system timer: a compare landed after its time\n");
      continue;
    }
    auto r = co_await irq.wait(timer_line);
    if (r && st.matched(timer_channel))
      ++matches;
    st.clear(timer_channel); // before the next wait, which opens the line (level-triggered)
  }
  platform::print("system timer: %d of %d matches by interrupt\n", matches, n);
}

task<void> sleeper(exec::executor& ex, int n) {
  for (int i = 0; i < n; ++i)
    co_await ex.sleep_for(time::milliseconds(30));
}

task<void> app(exec::executor& ex, platform::interrupt_source& irq,
               bcm2835::system_timer<bus>& st) {
  exec::task_scope s(ex);
  s.spawn(system_timer_task(irq, st, 5));
  s.spawn(sleeper(ex, 4));
  co_await s.join();
}

std::optional<devicetree::node> node_of(const char* compatible) {
  std::optional<devicetree::node> found;
  platform::tree().each_compatible(compatible, [&](const devicetree::node& n) {
    found = n;
    return false;
  });
  return found;
}

#ifdef VTR_DEMO_MINI_UART
bool mini_uart_hello() {
  const auto& t = platform::tree();
  const auto mu = t.resolve("serial1");
  if (!mu || !mu->compatible("brcm,bcm2835-aux-uart"))
    return false;
  const auto clk = t.clock(*mu, 0);
  const auto base = t.cpu_reg(*mu, 0);
  const auto aux = clk ? t.cpu_reg(clk->provider, 0) : std::nullopt;
  const auto rate = t.clock_rate(*mu, 0);
  if (!base || !aux || !rate || !platform::map_mmio(phys_addr{base->address}, 0x40) ||
      !platform::map_mmio(phys_addr{aux->address}, 8))
    return false;
  bcm2835::aux_uart<bus, bus> u(bus(aux->address), bus(base->address));
  if (!u.init(*rate, 115200))
    return false;
  for (const char c : std::string_view("mini uart: hello from the AUX UART\r\n"))
    if (!u.put(c))
      return false;
  return true;
}
#endif
} // namespace

int vtr::platform::app_main() noexcept {
#if defined(VTR_DEMO_RESET)
  constexpr int mode = 1;
#elif defined(VTR_DEMO_POWEROFF)
  constexpr int mode = 2;
#else
  constexpr int mode = 0;
#endif
  if constexpr (mode == 1) {
    platform::print("resetting through the PM watchdog\n");
    platform::reset();
    platform::print("reset did not happen\n");
    return 1;
  } else if constexpr (mode == 2) {
    platform::print("powering off through the PM block\n");
    platform::finish(0); // no semihosting here: the PM block's halt ends the run
  }
  bool ok = true;
#ifdef VTR_DEMO_MINI_UART
  // The tree's stdout-path names the mini UART: the platform's console is on it already.
  ok &= platform::info().board.console == platform::board::console_kind::bcm2835_aux;
  ok &= mini_uart_hello();
#endif
  const auto stn = node_of("brcm,bcm2835-system-timer");
  const auto& t = platform::tree();
  const auto streg = stn ? t.cpu_reg(*stn, 0) : std::nullopt;
  const auto spec = stn ? t.interrupt(*stn, timer_channel) : std::nullopt;
  if (!streg || !spec || !platform::map_mmio(phys_addr{streg->address}, 0x1000)) {
    platform::print("no system timer in the tree\n");
    return 1;
  }
  bcm2835::system_timer<bus> st(bus(streg->address));
  platform::clock clock;
  exec::executor ex{time::clock_ref(clock)};
  platform::interrupt_source irq(ex);
  platform::interrupt_lines lines;
  lines.set_sink(&irq);
  if (!platform::bind_irq(irq, *spec, timer_line)) {
    platform::print("system timer interrupt <%u %u> cannot be bound\n", spec->cells[0],
                    spec->cells[1]);
    return 1;
  }
  platform::idle_source idle;
  const auto start = clock.now();
  exec::run(ex, app(ex, irq, st), idle, irq);
  const auto took = clock.now() - start;
  const auto irqs = platform::interrupts_taken();
  platform::print(
      "generic timer: woke %llu times; system timer interrupts %llu, foreign %llu, "
      "spurious %llu, in %lld ms\n",
      static_cast<unsigned long long>(irqs.timer), static_cast<unsigned long long>(irqs.device),
      static_cast<unsigned long long>(irqs.foreign), static_cast<unsigned long long>(irqs.spurious),
      static_cast<long long>(took.ns / 1'000'000));
  ok &= matches == 5 && irqs.timer > 0 && irqs.device >= 5;
  // The system timer as a second clock: it advanced with the generic timer.
  bcm2835::system_clock<bus> sc{bus(streg->address)};
  const auto a = sc.now();
  const auto g = clock.now();
  ok &= a.ns > 0 && g.ns > 0;

  std::array<std::byte, 64> random{};
  platform::entropy e;
  const bool filled = e.fill(random);
  platform::print("entropy: %s, %s\n", platform::entropy_name(), filled ? "64 bytes" : "FAILED");
  ok &= filled;
  if (ok)
    platform::print("bcm demo ok\n");
  return ok ? 0 : 1;
}
