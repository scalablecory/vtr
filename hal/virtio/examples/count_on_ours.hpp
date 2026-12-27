// Finds the disk that a machine counts its starts on, among all that it has.
#pragma once

#include "start_counter.hpp"

#include <array>
#include <cstddef>
#include <vtr/core/failure.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/virtio/disk.hpp>

// guide: count
namespace virtio = vtr::virtio;

// Counts this start on the first disk that says "starts: ", and returns the number. 0 when no
// disk does. `line` is the message that a disk sends when it has an answer.
template <class Pc, class Disk, class Print>
vtr::task<unsigned> count_on_ours(Pc& pc, Disk& disk, vtr::machine::msi_message line, Print print) {
  static std::array<std::byte, 4096> storage; // the disk writes here
  for (const vtr::pci::address place : pc.all(virtio::is_disk)) {
    try {
      disk.start(place, {.interrupt = line}); // and leaves the one before
      const unsigned starts = co_await count_start(disk, vtr::lease::borrow(storage));
      if (starts != 0)
        co_return starts;
    } catch (const vtr::failure& failed) {
      print("a disk that does not work: %s\n", failed.what()); // ours may be the next
    }
  }
  co_return 0;
}
// guide: end
