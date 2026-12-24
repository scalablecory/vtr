// Starts one worker on each core that this program may use, and keeps it there.
#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>
#include <vtr/topology/linux.hpp>

namespace topo = vtr::topology;

int main() {
  topo::machine pc;
  topo::linux_sysfs::discover(pc); // asks Linux, once, at the start

  std::vector<std::jthread> workers;
  std::atomic<unsigned> in_place = 0;
  for (unsigned node = 0; node < pc.node_count; ++node) {
    const topo::cpu_set chosen = pc.one_per_core(node);
    for (unsigned cpu = 0; cpu < topo::max_cpus; ++cpu)
      if (chosen.contains(cpu))
        workers.emplace_back([cpu, &in_place] {
          if (topo::linux_sysfs::pin_this_thread(cpu))
            ++in_place;
          // ... and serves requests from here on
        });
  }
  const std::size_t started = workers.size();
  workers.clear(); // waits for them

  std::printf("%u processors\n%zu workers\n", pc.cpu_count, started);
  std::puts(in_place == started ? "each on a core of its own" : "Linux refused some of them");
}
