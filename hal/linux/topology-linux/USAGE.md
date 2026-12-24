# topology-linux: one worker to a core, on Linux

`std::thread::hardware_concurrency()` says 32, and the machine has 16 cores. A server with
32 workers makes them share; if it has 16, Linux may put two on one core and leave another
idle.
[`topology`](../../../libraries/platform/topology/USAGE.md) plans who goes where, from a
description of the machine. This library asks Linux for that description, and puts a
thread in its place. If nobody but you starts the program, `taskset` and a number in its
settings do as well. The library `hwloc` does the same for more systems and devices; this
one is three calls.

## What you get

Link `vtr::topology-linux`, and include `<vtr/topology/linux.hpp>`. In
`vtr::topology::linux_sysfs` there are three calls:

- **`discover(pc)`** fills a `topology::machine`: processors, cores, caches and banks of
  memory (NUMA nodes), and which of them this program may use, by `taskset` or by a
  container's list of processors. It reads a few small files for each processor and each
  cache, which took 5.2 ms on a Ryzen 9 5950X with 32 of them
  ([README](README.md#benchmarks)), so call it once, at the start. It cannot fail: what
  Linux does not say is left out and counted in the answer, and if there is no list at
  all, `pc.fallback` is set and each processor counts as a core.
- **`pin_this_thread(cpu)`** keeps the thread that calls it on one processor. `false`
  means that Linux refused, and the thread runs on, wherever Linux puts it.
- **`this_process_affinity()`** is the set of processors that the calling thread may use.

**It does not see a limit on time.** `docker run --cpus 2` leaves the program all
processors, for two processors' worth of time in all. It then starts far too many workers.
Use `--cpuset-cpus` instead, or read `/sys/fs/cgroup/cpu.max`.

**Pin only on a machine of your own.** Linux moves a thread away from a processor that is
busy with another program. It cannot move a pinned one.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## What then works

<!-- example: examples/discover.cpp -->
```cpp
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
```

<!-- output: examples/discover.out -->
```text
... processors
... workers
each on a core of its own
```

On the Ryzen it said 32 processors and 16 workers. Under `taskset -c 0-3` they are 32 and
2, since processors 0 and 1 share a core there, and 2 and 3. `pc` still describes the
whole machine, and `one_per_core` chooses only among those that the program may use.

To put workers that share data on one cache, or to try your plan on a machine that you do
not have, see [`topology`'s guide](../../../libraries/platform/topology/USAGE.md).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It finds the machine and places the threads. The loop between the two is yours.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `for (unsigned cpu = 0; cpu < topo::max_cpus; ++cpu)` breaks 1: a set of processors
  cannot be walked through. Wanted: `for (unsigned cpu : pc.one_per_core(node))`.
- "A limit on CPU time" breaks 4: in a container with `--cpus 2` the program starts a
  worker for each core of the machine. Wanted: `pc.time_limit`, the processors' worth of
  time that the program has.
- Held by the release check: `tests/linux_test.cpp`.
