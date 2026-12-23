// A device's interrupt (an MSI) on each core in turn, also on cores whose APIC id is over
// 255: the message of msi_for_line has to name the core, where an id that is cut to eight
// bits names another, or none. QEMU's `edu` device raises one MSI for each write to a
// register. QEMU's test runner gives the cores such ids with --far-cores.
#include <atomic>
#include <cstdint>
#include <optional>
#include <vtr/exec/event_loop.hpp>
#include <vtr/platform/platform.hpp>

namespace {
using namespace vtr;
using platform::print;

constexpr unsigned line = 9, cores_max = 4;
constexpr int rounds = 20;
constexpr std::uint16_t edu_vendor = 0x1234, edu_device = 0x11e8;
constexpr std::size_t raise_word = 0x60 / 4, acknowledge_word = 0x64 / 4; // edu's registers

platform::config_access config = platform::config_access{};
std::optional<pci::device<platform::config_access>> device;
pci::msi_info message;
volatile std::uint32_t* registers = nullptr;
std::atomic<unsigned> turn{0}; // the core that has the device

struct core_result {
  std::uint32_t id = 0;
  int taken = 0;            // of its own rounds
  std::uint64_t in_all = 0; // of every core's: its interrupts at the end
};
core_result results[cores_max];

// Has the device interrupt this core, and waits at most 100 ms for each.
void take_turn(unsigned core) noexcept {
  const platform::clock clock;
  core_result& result = results[core];
  result.id = platform::this_core_id();
  const auto to = platform::msi_for_line(line);
  if (!device->enable_msi(message, to.address, to.data))
    return;
  for (int i = 0; i < rounds; ++i) {
    const std::uint64_t before = platform::interrupts_taken().device;
    const time::instant until = clock.now() + time::milliseconds(100);
    registers[raise_word] = 1;
    while (platform::interrupts_taken().device == before && clock.now() < until)
      platform::cpu::pause();
    result.taken += platform::interrupts_taken().device == before + 1 ? 1 : 0;
    registers[acknowledge_word] = 1;
  }
}

void run_core(unsigned core) noexcept {
  platform::clock clock;
  exec::executor ex{time::clock_ref(clock)};
  exec::interrupt_source irq(ex);
  platform::set_interrupt_sink(&irq);
  while (turn.load(std::memory_order_acquire) != core)
    platform::cpu::pause();
  take_turn(core);
  turn.fetch_add(1, std::memory_order_acq_rel);
  // Those meant for another core are counted too, until the last has had its turn.
  while (turn.load(std::memory_order_acquire) < cores_max)
    platform::cpu::pause();
  results[core].in_all = platform::interrupts_taken().device;
  platform::set_interrupt_sink(nullptr);
  turn.fetch_add(1, std::memory_order_acq_rel);
}
} // namespace

int vtr::platform::app_main() noexcept {
  config = platform::pci_config();
  pci::enumerate(config, [](pci::device<config_access>& each) {
    if (each.vendor() == edu_vendor && each.device_id() == edu_device)
      device.emplace(each);
  });
  if (!device || !device->read_msi(message)) {
    print("msi cores: no edu device\n");
    return 1;
  }
  const pci::bar window = device->read_bar(0);
  device->set_command(pci::cmd::memory | pci::cmd::bus_master);
  registers =
      static_cast<volatile std::uint32_t*>(map_mmio(phys_addr{window.base.value}, window.size));
  const unsigned running = platform::start_cores(cores_max, &run_core);
  print("msi cores: %u of %u cores started\n", running, cores_max);
  if (running != cores_max || registers == nullptr)
    return 1;
  run_core(0);
  while (turn.load(std::memory_order_acquire) < 2 * cores_max)
    platform::cpu::pause();
  bool ok = true;
  for (unsigned core = 0; core < cores_max; ++core) {
    const core_result& r = results[core];
    print("msi cores: core %u, APIC id %u: %d of %d taken, %u in all\n", core, r.id, r.taken,
          rounds, static_cast<unsigned>(r.in_all));
    ok = ok && r.taken == rounds && r.in_all == static_cast<std::uint64_t>(rounds);
  }
  print(ok ? "msi cores ok\n" : "msi cores FAILED\n");
  return ok ? 0 : 1;
}
