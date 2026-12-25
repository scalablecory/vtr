// The image code of nvme's usage guide, booted: hal/nvme/examples/nvme_pc.cpp itself is linked into
// this image (CMakeLists.txt), and says what is on each NVMe drive. It writes to none.
#include <vtr/platform/pci_devices.hpp>
#include <vtr/platform/platform.hpp>

// From hal/nvme/examples/nvme_pc.cpp: change both.
int report_drives(vtr::platform::pci_machine& pc, vtr::exec::executor& time,
                  vtr::platform::idle_source& idle, vtr::exec::interrupt_source& interrupts,
                  vtr::machine::msi_message line, void (*print)(const char*, ...));

int vtr::platform::app_main() noexcept {
  // guide: start
  tsc_clock clock;
  exec::executor time{time::clock_ref(clock)};
  exec::interrupt_source interrupts(time);
  interrupt_lines lines;
  lines.set_sink(&interrupts);
  idle_source idle;
  pci_machine pc = pci_devices();
  const int drives = report_drives(pc, time, idle, interrupts, lines.message_for(0), &print);
  // guide: end
  // The processor slept until the drives called: the timer ran for the milliseconds of the starts.
  const interrupt_counts woken = interrupts_taken();
  print("%d drives, woken %u times by them and %u by the timer\n", drives,
        static_cast<unsigned>(woken.device), static_cast<unsigned>(woken.timer));
  return drives == 2 && woken.device != 0 ? 0 : 1;
}
