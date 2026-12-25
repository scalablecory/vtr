// Target program (decision 0246, proposed): it is not built, and `nvme::drive`, `pci::host` and
// the simulated PC do not exist yet.
//
// Says what is on each NVMe drive of a PC. The processor sleeps while a drive works, and a drive
// that stops answering costs half a minute and not the program: it is switched off, which ends all
// the requests that it had, and not only the slow one.
#include "disk_report.hpp"

#include <array>
#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/nvme/drive.hpp>
#include <vtr/nvme/testing/sim_pc.hpp>
#include <vtr/sim/world.hpp>

// `pc` is the machine's PCI, `line` the message that a drive sends when it has done something.
vtr::task<void> look(auto& pc, auto& drive, vtr::machine::msi_message line, auto print) {
  alignas(4) static std::array<std::byte, 4096> block;
  int n = 0;
  for (const vtr::pci::address place : pc.all(vtr::nvme::is_drive)) {
    print("drive %d: ", ++n);
    try {
      co_await drive.start(place, {.interrupt = line}); // one after another in the same object
      co_await report(drive, vtr::lease::borrow(block), print);
    } catch (const vtr::failure& e) {
      print("%s\n", e.what());
    }
  }
  if (n == 0)
    print("no NVMe drive in this machine\n");
}

// In an image: the platform's `pc`, its interrupts and what lets the processor sleep.
void look_on_pc(auto& pc, auto& time, auto& idle, auto& interrupts, vtr::machine::msi_message line,
                void (*print)(const char*, ...)) {
  vtr::nvme::drive drive(pc, time);
  vtr::exec::run(time, look(pc, drive, line, print), idle, interrupts, drive);
}

// On the bench: four drives, of which one works.
int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  vtr::nvme::testing::sim_pc pc(world);
  pc.add({.blocks = 1'000'000});
  pc.add({.never_ready = true});
  pc.add({.metadata_bytes = 8});
  pc.add({.blocks = 1'000'000, .mute_after = 12}); // answers its start, and then no more
  vtr::nvme::drive drive(pc, time);
  vtr::exec::run(time, look(pc, drive, pc.line(0), &std::printf), world, pc, drive);
}
// drive 1: 512 MB, in blocks of 512 bytes
//   no partitions
// drive 2: the drive is there and does not get ready in the time that it asked for
// drive 3: the drive's blocks carry extra bytes, which this driver cannot use: format it without
// drive 4: 512 MB, in blocks of 512 bytes
// the drive stopped answering and was switched off: it can be started again
