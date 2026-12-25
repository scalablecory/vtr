// Goes through the NVMe drives of a PC, real or simulated, and says what is on each.
#pragma once

#include "disk_report.hpp"

#include <array>
#include <cstddef>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/nvme/drive.hpp>

// guide: look
// `pc` is the machine's PCI bus, and `line` the message that a drive sends when it has done
// something. Returns how many drives there are.
template <class Pc, class Drive, class Print>
vtr::task<int> look(Pc& pc, Drive& drive, vtr::machine::msi_message line, Print print) {
  alignas(4) static std::array<std::byte, 4096> block; // the drive writes here
  int found = 0;
  for (const vtr::pci::address place : pc.all(vtr::nvme::is_drive)) {
    print("drive %d: ", ++found);
    try {
      co_await drive.start(place, {.interrupt = line}); // which leaves the one before
      if (const auto size = drive.geometry().block_size; size > block.size())
        print("blocks of %u bytes, too large for this program\n", size);
      else
        co_await report(drive, vtr::lease::borrow(block), print);
    } catch (const vtr::failure& failed) {
      print("%s\n", failed.what());
    }
  }
  co_return found;
}
// guide: end
