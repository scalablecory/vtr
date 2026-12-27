// The start counter on disks that fail, each in its own way, and what the program says.
#include "start_counter.hpp"

#include <array>
#include <cstddef>
#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/virtio/disk.hpp>
#include <vtr/virtio/testing/sim_pc.hpp>

namespace virtio = vtr::virtio;

namespace {

using vm = virtio::testing::sim_pc<vtr::sim::world>;
using vm_disk = virtio::disk<vm, vtr::exec::executor>;

// guide: life
vtr::task<void> life(vm& pc, std::size_t slot, vm_disk& disk, vtr::exec::executor& loop) {
  static std::array<std::byte, 4096> storage;
  const auto from = loop.now();
  try {
    disk.start(pc.place(slot), {.interrupt = pc.line(0)});
    const unsigned starts = co_await count_start(disk, vtr::lease::borrow(storage));
    if (starts != 0)
      std::printf("start number %u\n", starts);
    else
      std::puts("somebody else's disk, left alone");
  } catch (const vtr::failure& failed) {
    std::printf("%s (after %d s)\n", failed.what(),
                static_cast<int>((loop.now() - from).ns / 1'000'000'000));
  }
}
// guide: end

} // namespace

int main() {
  // guide: disks
  vtr::sim::world world;
  vm pc(world);
  pc.add_disk({.text = "starts: "});
  pc.add_disk({.text = "somebody else's"});
  const std::size_t worn = pc.add_disk({.text = "starts: "});
  pc.disk(worn).force_status = virtio::blk_req::ioerr; // it cannot read this block
  pc.add_disk({.text = "starts: ",
               .device = {.features = virtio::feature::version_1 | virtio::blk_feature::ro}});
  pc.add_disk({.text = "starts: ", .mute = true});
  pc.add_disk({.device = {.never_resets = true}});
  // guide: end

  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vm_disk disk(pc, loop);
  const char* const names[] = {"good:", "another's:", "worn:", "read-only:", "silent:", "dead:"};
  for (std::size_t slot = 0; slot < std::size(names); ++slot) {
    std::printf("%-12s ", names[slot]);
    vtr::exec::run(loop, life(pc, slot, disk, loop), world, pc, disk);
  }
}
