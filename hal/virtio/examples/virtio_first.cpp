// A virtual machine that counts its starts on its disk, on the desk: the machine is simulated. It
// has three disks. The first is somebody else's, the second never answers, the third is ours.
#include "count_on_ours.hpp"

#include <cstdio>
#include <vtr/exec/run.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/virtio/testing/sim_pc.hpp>

int main() {
  vtr::sim::world world; // its time goes by at once when nobody has anything to do
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor time{vtr::time::clock_ref(clock)};

  virtio::testing::sim_pc pc(world);
  pc.add_disk({.text = "somebody else's"});
  pc.add_disk({.mute = true});
  pc.add_disk({.text = "starts: "});

  virtio::disk disk(pc, time);
  for (int start = 0; start < 2; ++start) {
    const unsigned number =
        vtr::exec::run(time, count_on_ours(pc, disk, pc.line(0), &std::printf), world, pc, disk);
    std::printf("start number %u, after %d s\n", number,
                static_cast<int>(time.now().ns / 1'000'000'000));
  }
}
