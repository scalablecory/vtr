// Starts one worker on each core that this program may use, and no more than it has time for,
// and keeps each in its place.
#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>
#include <vtr/topology/linux.hpp>

namespace topo = vtr::topology;

int main() {
  topo::machine pc;
  topo::linux_sysfs::discover(pc); // asks Linux, once, at the start
  const topo::cpu_set cores = pc.one_per_core();
  // A container may be held to the time of 1.5 processors, say. Then two workers use it up.
  const double time = topo::linux_sysfs::cpu_time().value_or(cores.count());

  std::vector<std::jthread> workers;
  std::atomic<unsigned> in_place = 0;
  for (const unsigned cpu : cores) {
    if (static_cast<double>(workers.size()) >= time)
      break;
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
