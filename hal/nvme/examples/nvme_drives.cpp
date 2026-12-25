// Looks at the drives of a simulated PC, of which one works.
#include "look_at_drives.hpp"

#include <cstdio>
#include <vtr/exec/run.hpp>
#include <vtr/nvme/drive.hpp>
#include <vtr/nvme/testing/sim_pc.hpp> // the simulated PC: only a bench needs it
#include <vtr/sim/world.hpp>

int main() {
  // guide: bench
  vtr::sim::world world;
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor time{vtr::time::clock_ref(clock)};

  vtr::nvme::testing::sim_pc pc(world);
  pc.add({.blocks = 1'000'000});
  pc.add({.never_ready = true});
  pc.add({.metadata_bytes = 8});
  pc.add({.blocks = 1'000'000, .mute_after = 6}); // it answers its start, and then no more

  vtr::nvme::drive drive(pc, time);
  vtr::exec::run(time, look(pc, drive, pc.line(0), &std::printf), world, pc, drive);
  // guide: end
}
