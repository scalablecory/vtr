// A virtual machine that counts its starts on its disk, switched on three times. Here the disk is
// a simulated one from the driver's own tests; in the machine it is the real one.
#include "../tests/sim_blk_device.hpp" // the simulated disk
#include "../tests/sim_device.hpp"     // and the memory that it works on
#include "start_counter.hpp"

#include <array>
#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/virtio/blk.hpp>

namespace virtio = vtr::virtio;

namespace {

using hardware = virtio::testing::sim_blk_device;
using driver = virtio::blk_device<hardware, virtio::testing::host_dma>;

// The simulated disk answers at once: no time passes, and there is nothing to sleep for.
struct no_wait {
  vtr::time::instant now() const noexcept { return {}; }
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

vtr::task<void> machine_life(driver& disk, vtr::lease buffer) {
  std::printf("start number %u\n", co_await count_start(disk, std::move(buffer)));
}

// From power on to power off: only the disk is still there the next time.
bool switch_on(hardware& device) {
  virtio::testing::host_dma dma;
  alignas(64) std::array<std::byte, driver::memory_needed(128)> rings{};
  driver disk;
  if (!disk.init(device, dma, rings, {})) {
    std::puts("the disk does not start");
    return false;
  }
  std::array<std::byte, 4096> storage; // the largest block that disks have
  no_wait machine;
  vtr::exec::executor loop{vtr::time::clock_ref(machine)};
  vtr::exec::run(loop, machine_life(disk, vtr::lease::borrow(storage)), machine, disk);
  return true;
}

} // namespace

int main() {
  hardware device; // 1 MiB of zeros
  std::memcpy(device.disk.data(), "starts: ", 8);
  return switch_on(device) && switch_on(device) && switch_on(device) ? 0 : 1;
}
