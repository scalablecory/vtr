// A PC with Hyper-V on it, simulated: its clock, its bus, and what it offers a virtual machine.
#pragma once

#include <algorithm>
#include <span>
#include <string_view>
#include <vtr/hyperv/testing/machine.hpp>
#include <vtr/hyperv/testing/storvsp_model.hpp>
#include <vtr/hyperv/testing/time_sync_model.hpp>

// guide: pc
struct simulated_pc {
  vtr::hyperv::testing::hypervisor hypervisor;
  vtr::hyperv::testing::virtual_loop clock; // stands still, until a program waits
  vtr::hyperv::testing::vmbus_host host{hypervisor, clock};
  vtr::hyperv::testing::time_service time{host, clock};
  vtr::hyperv::testing::storvsp controller{host};
  vtr::hyperv::testing::scsi_disk disk; // 256 blocks of 512 bytes, all zeros

  // The virtual machine has its disk at unit 1, and block 0 starts with `mark`.
  explicit simulated_pc(std::string_view mark) {
    host.add(time.device);
    host.add(controller.device);
    controller.attach(disk, 1);
    std::ranges::copy(std::as_bytes(std::span(mark)), disk.stable.begin());
  }
};
// guide: end
