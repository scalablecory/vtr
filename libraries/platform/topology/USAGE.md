# topology: which processors share a core, a cache or memory

A machine with 32 processors has perhaps 16 cores, and two caches that do not know of each
other. Start 16 workers on the first 16 processors that you find, and on one machine each
has a core for itself, and on the next they sit in pairs while half of the cores idle.
This library describes a machine in one value and answers what a program that places its
own threads asks: which processors share a core, a cache, a bank of memory, and which of
them am I allowed to use at all.

## A first program

A server wants one worker to a core, and the workers that share a cache in one group, so
that a group can share its data. Where do they belong on your machine?

<!-- example: examples/topology_here.cpp -->
```cpp
// Where a server's workers belong on the machine that this runs on.
#include "place_workers.hpp"
#include <vtr/topology/linux.hpp>

int main() {
  topo::machine pc;
  topo::linux_sysfs::discover(pc); // asks Linux, once, at the start
  std::println("{} of {} processors are ours:", pc.usable().count(), pc.cpu_count);
  place_workers(pc);
}
```

The plan is a function of its own, `examples/place_workers.hpp`:

<!-- example: examples/place_workers.hpp -->
```cpp
// The plan of a server for its workers: one to a core, in groups that share a cache.
#pragma once
#include <print>
#include <vtr/topology/topology.hpp>

namespace topo = vtr::topology;

inline void place_workers(const topo::machine& pc) {
  for (const topo::cpu_group group : pc.groups(pc.one_per_core(), 3)) {
    if (group.cache)
      std::print("  {} MiB of cache for the workers on", double(group.cache->size) / 1048576);
    else
      std::print("  no level 3 cache is known for the workers on");
    for (const unsigned id : group.cpus)
      std::print(" {}", id);
    std::println("");
  }
}
```

What it prints, with `...` for what depends on the machine:

<!-- output: examples/topology_here.out -->
```text
... of ... processors are ours:
  ... for the workers on ...
...
```

On a Ryzen 9 5950X, in WSL, it says 32 of 32 processors, and one group: 32 MiB of cache
for the workers on 0, 2, 4 and so on to 30, since 0 and 1 share a core there. Start it
with `taskset -c 4-9`, and 6 of 32 are ours, with workers on 4, 6 and 8.

A `machine` is a plain struct that you fill and read: processors with their core, socket
(`package`) and memory (`node`), caches with the processors that share them, and `allowed`
for the ones that are yours. Leave that empty and all of them are; `usable()` says which
that makes. `one_per_core()` picks the lowest allowed processor of each core. It gives a
`cpu_set`, which a loop goes through, and which `&`, `|` and `-` cut, join and take from
each other. `groups` puts each of your workers into one group, with the cache that the
group shares. Those of which no cache is known come last, one group for each socket's
memory, with no `cache`: whether they share one, nobody said. Link `vtr::topology`.

The struct is filled by [`topology-linux`](../../../hal/linux/topology-linux/USAGE.md), a
component of its own: link `vtr::topology-linux` for it. `discover` reads the processors,
caches and nodes from `/sys`, and sets `allowed` to the list of processors that `taskset`
or a container left to the process. A container can also be held to a share of the time on
all of them: `linux_sysfs::cpu_time()` says how much, and more workers than that are too
many. Then `pin_this_thread(id)` puts a thread on its processor. The example
`examples/multicore-http/main.cpp` of this repository finds its processors and pins its
threads with these calls.

There is no such call for Windows yet. A kernel without an operating system fills the
struct from its firmware's tables; the library `acpi` finds them. And a program can write
a machine down, one processor at a time, here six cores whose two threads are neighbours,
with a cache for each three cores:

<!-- example: examples/topology_pairs.cpp#neighbours -->
```cpp
topo::machine m; // six cores of two threads, whose numbers are neighbours
for (std::uint16_t id = 0; id < 12; ++id)
  m.add_cpu({.id = id, .core = static_cast<std::uint16_t>(id / 2)});
for (const auto* cpus : {"0-5", "6-11"})
  m.add_cache({.level = 3, .size = 16 << 20, .shared = *topo::parse_cpu_list(cpus)});
```

Give each core of a socket a number of its own: two processors with the same `core` and
`package` are threads of one core. `add_cpu` returns `false` for a processor that is there
already, and for one that does not fit, which it counts in `cpus_ignored`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Give one thread a core of its own

On a server, memory belongs to a socket, and a thread that uses the other socket's waits
longer. So plan each node for itself. Here one thread on each has to answer fast, and
gets a core that the rest of the program leaves alone, its second thread too. Other
programs can still run there. To keep them off is for the system's administrator, but the
plan can tell when a part of the core is not even yours.

<!-- example: examples/topology_nodes.cpp#server -->
```cpp
// Two sockets with their own memory, four cores in each, two threads in each core.
share_out(topo::machine::uniform({.packages = 2, .cores = 4, .threads = 2}));
```

<!-- example: examples/topology_nodes.cpp#share -->
```cpp
void share_out(const topo::machine& m) {
  for (unsigned node = 0; node < m.node_count; ++node) {
    const topo::cpu_set ours = m.node_cpus(node) & m.usable();
    if (ours.empty())
      continue; // nothing on this node is ours
    const unsigned fast = ours.first();
    const topo::cpu_set its_core = m.smt_siblings(fast);

    std::println("node {}: {} answers fast", node, fast);
    if ((its_core - ours).empty())
      print("nothing else of ours on its core:", its_core);
    else
      print("others may run on its core:", its_core);
    print("work on:", ours - its_core); // none, if the node has only that core
  }
}
```

<!-- output: examples/topology_nodes.out -->
```text
node 0: 0 answers fast
  nothing else of ours on its core: 0 8
  work on: 1 2 3 9 10 11
node 1: 4 answers fast
  nothing else of ours on its core: 4 12
  work on: 5 6 7 13 14 15
```

(`print` is a few lines of the example that write a set.) `smt_siblings(id)` gives all
processors on the core of `id`, itself included. Cores are counted within their socket, so
core 0 is there twice, and the library keeps the two apart. `node_cpus(node)` gives all
processors of a node. Both speak of the machine and not of what you may use, hence the `&`
with `usable()`.

If the fast thread serves a network card, it belongs on the card's node:
`linux_sysfs::node_of_interface("eth0")` of `topology-linux` names it.

`one_per_core` takes 20 us for 128 processors on a laptop of 2014, and four times that for
twice as many, so ask when the program starts, and keep the answer.

## Find a partner that shares the cache

Two threads that hand data to each other want two cores and one cache.

<!-- example: examples/topology_pairs.cpp#partner -->
```cpp
// One processor on another core than `id` that shares its level 3 cache and is ours to use.
std::optional<unsigned> partner_of(const topo::machine& m, unsigned id) {
  const topo::cache* cache = m.cache_of(id, 3);
  if (!cache)
    return std::nullopt; // not known
  const topo::cpu_set others = (cache->shared & m.usable()) - m.smt_siblings(id);
  if (others.empty())
    return std::nullopt;
  return others.first();
}
```

On the machine with six cores from above, where processors 4 and 8 to 11 are somebody
else's:

<!-- example: examples/topology_pairs.cpp#use -->
```cpp
m.allowed = *topo::parse_cpu_list("0-3,5-7");
for (const unsigned id : {0u, 2u, 6u})
  if (const auto partner = partner_of(m, id))
    std::println("{} hands its data to {}", id, *partner);
  else
    std::println("{} has nobody to share its cache with", id);
```

<!-- output: examples/topology_pairs.out -->
```text
0 hands its data to 2
2 hands its data to 0
6 has nobody to share its cache with
```

The set `shared` alone is not the answer. It has `id` itself in it, the second thread of
its core, and processors that are not yours.

## When it goes wrong

A plan is only as good as what is known. When nothing is, `single_node` makes a machine of
a number, and says of it that it is a guess. The struct holds 256 processors, and
`single_node` counts what does not fit, as `discover` does:

<!-- example: examples/topology_lists.cpp#guess -->
```cpp
topo::machine m;
topo::single_node(m, 300); // all that is known is a number
std::println("{} processors on {} node, {} ignored, a guess: {}", m.cpu_count, m.node_count,
             m.cpus_ignored, m.fallback);
```

It prints the last line of the output below. In a guess each processor counts as a core,
so `one_per_core` gives all of them, second threads too.

There is room for the caches of 256 cores, three for each and a level 3 for each four of
them; `caches_ignored` counts any more. That makes a `machine` 41 KiB, so mind where you
put one in an image with small stacks. `cache_of` answers `nullptr` for a cache that is
not there, and some machines have no level 3 at all. A plan by level 3 needs an answer for
that, as the first program has for a group without a `cache`. A cache whose `size` is 0 is
one of unknown size.

Lists of processors arrive as text, from Linux or from your own settings.
`parse_cpu_list` reads them, and refuses a wrong one whole:

<!-- example: examples/topology_lists.cpp#lists -->
```cpp
for (const auto* text : {"0-3,8", "", "0-511", "3-1", "0-3,", "0,x"}) {
  unsigned ignored = 0;
  if (const auto cpus = topo::parse_cpu_list(text, &ignored))
    std::println("'{}': {} processors, {} ignored", text, cpus->count(), ignored);
  else
    std::println("'{}': not a list", text);
}
```

<!-- output: examples/topology_lists.out -->
```text
'0-3,8': 5 processors, 0 ignored
'': 0 processors, 0 ignored
'0-511': 256 processors, 256 ignored
'3-1': not a list
'0-3,': not a list
'0,x': not a list
256 processors on 1 node, 44 ignored, a guess: true
```

What comes back is a `std::optional`. The first program puts a `*` before its calls
because the text is its own; yours comes from a user, so check. A processor past 255 is
ignored and counted, and one that the machine does not have is in the set all the same,
until `usable()` drops it. And mind the empty list: it is a good one, and as `allowed` it
means every processor.

## Testing your program

Give your plan a `const machine&`, as `place_workers` does, and it runs for any machine
you can write down: one core, four sockets, processor 0 missing, a container with one
thread of each core. No such machine is needed, and no thread is started. Here is the
first program's plan on three that are not on your desk:

<!-- example: examples/topology_workers.cpp -->
```cpp
// Tries the plan for a server's workers on machines that are not here.
#include "place_workers.hpp"

int main() {
  // A desktop with 16 cores of two threads, where each half of the cores has its own cache.
  topo::machine pc = topo::machine::uniform({.packages = 1, .cores = 16, .threads = 2});
  for (const auto* cpus : {"0-7,16-23", "8-15,24-31"})
    pc.add_cache({.level = 3, .size = 32 << 20, .shared = *topo::parse_cpu_list(cpus)});
  std::println("the whole machine:");
  place_workers(pc);

  pc.allowed = *topo::parse_cpu_list("6-9,20-23");
  std::println("in a container that has processors 6-9 and 20-23:");
  place_workers(pc);

  std::println("a small board, of which only the number is known:");
  place_workers(topo::machine::uniform({.cores = 4}));
}
```

<!-- output: examples/topology_workers.out -->
```text
the whole machine:
  32 MiB of cache for the workers on 0 1 2 3 4 5 6 7
  32 MiB of cache for the workers on 8 9 10 11 12 13 14 15
in a container that has processors 6-9 and 20-23:
  32 MiB of cache for the workers on 6 7 20 21
  32 MiB of cache for the workers on 8 9
a small board, of which only the number is known:
  no level 3 cache is known for the workers on 0 1 2 3
```

The container is the interesting one. It has eight processors and only six cores: 22 and
23 are the second threads of the cores that 6 and 7 are on, which have their workers
already.

For a machine of equal parts `uniform` is enough. It numbers as Linux does on many PCs,
first one thread of every core, then the second ones, and gives each socket memory of its
own.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is ready to place threads on Linux, and a web server of this repository does. The
number that it stops at is 256 processors: a larger server is described and used in part,
and `cpus_ignored` says how many are left out.
