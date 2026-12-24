// A PC with Hyper-V on it, simulated: its clock, its bus, and what it offers a virtual machine.
#pragma once

#include "boot_diary.hpp"
#include <algorithm>
#include <array>
#include <string_view>
#include <vtr/exec/event_loop.hpp>
#include <vtr/hyperv/testing/storvsp_model.hpp>
#include <vtr/hyperv/testing/time_sync_model.hpp>
#include <vtr/hyperv/testing/vmbus_host.hpp>

// guide: pc
struct simulated_pc {
  hv::testing::hypervisor hypervisor;
  hv::testing::virtual_loop clock; // stands still, until a program waits
  hv::testing::vmbus_host host{hypervisor, clock};
  hv::testing::time_service time{host, clock};
  hv::testing::storvsp controller{host};
  hv::testing::scsi_disk disk; // 256 blocks of 512 bytes, all zeros

  // The virtual machine has its disk at unit 1, and block 0 starts with `mark`.
  explicit simulated_pc(std::string_view mark) {
    host.add(time.device);
    host.add(controller.device);
    controller.attach(disk, 1);
    std::ranges::copy(std::as_bytes(std::span(mark)), disk.stable.begin());
  }

  // Switches the virtual machine on, and off again when `program` has ended. What the start-up
  // code of an image makes is made here.
  template <class Program>
  void run(Program program) {
    static hv::page messages, events;
    const hv::features everything{.privileges = ~0ull, .direct_timers = true};
    hv::basic_synic<hv::testing::access> interrupts(everything, messages, events, {&hypervisor});
    interrupts.enable_source(hv::vmbus_source, 0x40);
    vtr::exec::executor loop{vtr::time::clock_ref(clock)};
    hv::vmbus_interrupts channels(interrupts);
    std::array<hv::offer_slot, 8> offers;
    std::array<hv::gpadl_slot, 4> shares;
    hv::vmbus bus(loop, host, interrupts, offers, shares);
    hv::storvsc disks(loop, bus, channels);
    std::optional<hv::host_time> told;
    vm_devices vm{loop, bus, channels, disks, 0, told};
    vtr::exec::run(loop, program(vm), clock, bus, channels, disks);
  }
};
// guide: end
