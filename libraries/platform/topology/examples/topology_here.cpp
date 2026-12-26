// Where a server's workers belong on the machine that this runs on.
#include "place_workers.hpp"
#include <vtr/topology/linux.hpp>

int main() {
  topo::machine pc;
  topo::linux_sysfs::discover(pc); // asks Linux, once, at the start
  std::println("{} of {} processors are ours:", pc.usable().count(), pc.cpu_count);
  place_workers(pc);
}
