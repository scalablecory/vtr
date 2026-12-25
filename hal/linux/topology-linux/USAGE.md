# topology-linux: one worker to a core, on Linux

`std::thread::hardware_concurrency()` says 32, and the machine has 16 cores. A server with
32 workers makes them share; if it has 16, Linux may put two on one core and leave another
idle.
[`topology`](../../../libraries/platform/topology/USAGE.md) plans who goes where, from a
description of the machine. This library asks Linux for that description, and puts a
thread in its place. If nobody but you starts the program, `taskset` and a number in its
settings do as well. The library `hwloc` does the same for more systems and devices; this
one is five calls.

## What you get

Link `vtr::topology-linux`, and include `<vtr/topology/linux.hpp>`. In
`vtr::topology::linux_sysfs` there are five calls:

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
- **`cpu_time()`** is the time that the program may use, in processors: 1.5 under `docker
  run --cpus 1.5`. Nothing means that there is no limit.
- **`node_of_interface("eth0")`** is the bank of memory that a network card is plugged in
  next to. A thread that serves the card belongs on that node. Nothing means that Linux
  does not know, which is usual on a machine with one node.

**A limit on time is not a limit on processors.** `docker run --cpus 2` leaves the program
all of them, for two processors' worth of time in all. A program that asks only for its
processors starts far too many workers there. So ask for both, as below.

**Pin only on a machine of your own.** Linux moves a thread away from a processor that is
busy with another program. It cannot move a pinned one.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## What then works

<!-- example: examples/discover.cpp -->
```cpp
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

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It finds the machine and places the threads; the loop between the two is a few lines. The
limit on time and the node of a card are read as the kernel documents them, and tested on
files in that shape, not yet in a container or on a machine with two sockets. A machine
with more than 256 processors is used in part, and `pc.cpus_ignored` says so.

- Held by the release check: `tests/linux_test.cpp`.
