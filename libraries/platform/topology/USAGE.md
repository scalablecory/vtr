# topology: put each worker where its data is

A machine with 32 processors has perhaps 16 cores, and two caches that do not know of each
other. Start 16 workers on the first 16 processors that you find, and on one machine each
has a core for itself, and on the next they sit in pairs while half of the cores idle.
This library describes a machine in one value and answers what a program that places its
own threads asks: which processors share a core, a cache, a bank of memory, and which of
them am I allowed to use at all.

## A first program

A server wants one worker to a core, and the workers that share a cache in one group, so
that a group can share its data. The machine is written down in the program, so you can
try the plan for a machine that you do not have.

<!-- example: examples/topology_workers.cpp -->
```cpp
// Chooses the processors for a server's workers: one to a core, in groups that share a cache.
#include <cstdint>
#include <print>
#include <vtr/topology/topology.hpp>

namespace topo = vtr::topology;

// A desktop with 16 cores of two threads each, where each half of the cores has its own cache.
topo::machine desktop() {
  topo::machine pc;
  for (std::uint16_t id = 0; id < 32; ++id)
    pc.cpus[pc.cpu_count++] = {.id = id, .core = static_cast<std::uint16_t>(id % 16)};
  for (const auto* cpus : {"0-7,16-23", "8-15,24-31"})
    pc.add_cache({.level = 3, .size = 32 << 20, .shared = *topo::parse_cpu_list(cpus)});
  return pc;
}

void print_group(const topo::cpu_set& group) {
  for (unsigned id = 0; id < topo::max_cpus; ++id)
    if (group.contains(id))
      std::print(" {}", id);
  std::println("");
}

void place_workers(const topo::machine& pc) {
  for (unsigned node = 0; node < pc.node_count; ++node) {
    const topo::cpu_set workers = pc.one_per_core(node);
    for (const topo::cache& cache : pc.caches)
      if (cache.level == 3 && !(workers & cache.shared).empty()) {
        std::print("  {} MiB of cache for the workers on", cache.size >> 20);
        print_group(workers & cache.shared);
      }

    topo::cpu_set others; // of which no such cache is known
    for (unsigned id = 0; id < topo::max_cpus; ++id)
      if (workers.contains(id) && !pc.cache_of(id, 3))
        others.add(id);
    if (!others.empty()) {
      std::print("  no level 3 cache for the workers on");
      print_group(others);
    }
  }
}

int main() {
  topo::machine pc = desktop();
  std::println("the whole machine:");
  place_workers(pc);

  pc.allowed = *topo::parse_cpu_list("6-9,20-23");
  std::println("in a container that has processors 6-9 and 20-23:");
  place_workers(pc);

  topo::machine board;
  topo::single_node(board, 4); // all that is known is the number
  std::println("a small board:");
  place_workers(board);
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
a small board:
  no level 3 cache for the workers on 0 1 2 3
```

The container is the interesting one. It has eight processors and only six cores: 22 and
23 are the second threads of the cores that 6 and 7 are on, which have their workers
already.

A `machine` is a plain struct that you fill and read: processors with their core, socket
(`package`) and memory (`node`), caches with the processors that share them, and `allowed`
for the ones that are yours. Leave that empty and all of them are; `usable()` says which
that makes. What you leave out is one socket, one node and a cache for data and
instructions alike. `one_per_core(node)` picks the lowest allowed processor of each core
on that node, a socket's memory; most desktops have one node, number 0. It gives a
`cpu_set`, which `&` cuts down to those that are in another. Link `vtr::topology`.

For the machine that you are on, the component `topology-linux` fills the struct on Linux:
`topology::linux_sysfs::discover(m)` reads the processors, caches and nodes from `/sys`,
and sets `allowed` to the list of processors that `taskset` or a container left to the
process. (A container can also be held to a share of the time on all of them, and the
library does not see that: start fewer workers there.) Then `pin_this_thread(id)` puts a
thread on its processor. The plan above does not change, because it never knew where the
machine came from. The example `examples/multicore-http/main.cpp` of this repository finds
its processors and pins its threads with these calls.

A kernel without an operating system fills the struct from its firmware's tables; the
library `acpi` finds them. If you fill `cpus` yourself, stop at `topo::max_cpus`, 256:
nothing but your program checks that. And give each core of a socket a number of its own:
two processors with the same `core` and `package` are threads of one core.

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
topo::machine server() {
  topo::machine m;
  m.node_count = 2;
  for (std::uint16_t id = 0; id < 16; ++id) {
    const std::uint16_t socket = id / 4 % 2, core = id % 4;
    m.cpus[m.cpu_count++] = {.id = id, .core = core, .package = socket, .node = socket};
  }
  return m;
}
```

<!-- example: examples/topology_nodes.cpp#share -->
```cpp
void share_out(const topo::machine& m) {
  for (unsigned node = 0; node < m.node_count; ++node) {
    const topo::cpu_set cores = m.one_per_core(node);
    if (cores.empty())
      continue; // nothing on this node is ours
    const unsigned fast = cores.first();
    const topo::cpu_set its_core = m.smt_siblings(fast);

    const topo::cpu_set ours = m.node_cpus(node) & m.usable();
    topo::cpu_set work;
    for (unsigned id = 0; id < topo::max_cpus; ++id)
      if (ours.contains(id) && !its_core.contains(id))
        work.add(id);

    std::println("node {}: {} answers fast", node, fast);
    if ((its_core & m.usable()).count() == its_core.count())
      print("nothing else of ours on its core:", its_core);
    else
      print("others may run on its core:", its_core);
    print("work on:", work); // none, if the node has only that core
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

`one_per_core` takes 20 us for 128 processors on a laptop of 2014, and four times that for
twice as many, so ask when the program starts, and keep the answer.

## Find a partner that shares the cache

Two threads that hand data to each other want two cores and one cache.

<!-- example: examples/topology_pairs.cpp#partner -->
```cpp
// One processor on another core than `id` that shares its level 3 cache and is ours to use.
std::optional<unsigned> partner_of(const topo::machine& m, unsigned id) {
  const topo::cpu* self = m.find(id);
  const topo::cache* cache = m.cache_of(id, 3);
  if (!self || !cache)
    return std::nullopt; // no such processor, or its cache is not known
  const topo::cpu_set others = m.one_per_core(self->node) & cache->shared;
  for (unsigned other = 0; other < topo::max_cpus; ++other)
    if (others.contains(other) && !m.smt_siblings(id).contains(other))
      return other;
  return std::nullopt;
}
```

Six cores of two threads, a cache for each three of them, and processors 4 and 8 to 11 are
somebody else's:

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
that, as the first program has with `others`. A cache whose `size` is 0 is one of unknown
size.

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

Give your plan a `const machine&`, as `share_out` does, and it runs for any machine you
can write down: one core, four sockets, processor 0 missing, a container with one thread
of each core. No such machine is needed, and no thread is started.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is ready to place threads on Linux, and a web server of this repository does. There are
few questions to ask, so a plan of your own soon counts to 256.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `for (unsigned id = 0; id < topo::max_cpus; ++id)` breaks 1: a set cannot be gone
  through, so each program counts and asks. Wanted: `for (unsigned id : workers)`.
- `if (ours.contains(id) && !its_core.contains(id))` breaks 1: sets can be cut, and not
  joined or taken from each other. Wanted: `const cpu_set work = ours - its_core;`.
- `if (cache.level == 3 && !(workers & cache.shared).empty()) {` breaks 4: the groups that
  share a cache are what a plan starts from, and half of the plan is for processors
  without one. Wanted: `for (cpu_set group : pc.groups(workers, 3))`, each worker in one.
- `pc.cpus[pc.cpu_count++] = {.id = id, .core = static_cast<std::uint16_t>(id % 16)};`
  breaks 1: a machine for a test is written with a loop, a cast and a count kept by hand,
  and the 257th writes past the end. Wanted:
  `machine::uniform({.packages = 1, .cores = 16, .threads = 2})`, and an `add_cpu` that
  counts as `add_cache` does.
- "a limit on CPU time (a container's quota)" breaks 4: a plan starts a worker for each
  core of a machine of which it may use two. Wanted: `m.cpu_time`, in processors.
- "Device locality (which node a NIC or its queues are attached to)" breaks 4: a thread
  that serves a network card belongs on the card's node. Wanted: `m.node_of(device)`.
