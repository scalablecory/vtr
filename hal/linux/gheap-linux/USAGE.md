# gheap-linux: a heap that gives memory back to Linux while your program runs

Your server has let go of 350 MiB, and `top` still shows them. The C library keeps most of
what you free, and its `malloc_trim` hands it over in one step of some 20 ms, in which
nobody is served. This heap hands it over in small ones, whenever you have a moment. It is
[`gheap`](../../../libraries/core/gheap/USAGE.md), the heap that ends the program when it
finds a misused block, ready-made for a process on Linux.

**You may not need it.** Set `GLIBC_TUNABLES=glibc.malloc.hugetlb=1` in the environment of
a program on glibc 2.35 or later, and call `malloc_trim(0)` when it is idle. That is one
line of code, and most of what the first program shows ([below](#what-malloc-does)). Take
this heap when you want the checks as well, when you cannot set the environment, when the
program is never idle, or for one part of a program while the rest stays on `malloc`.

## A first program

<!-- example: examples/gheap_linux_first.cpp -->
```cpp
// A game server closes a dungeon while people play in the town, and gives its memory back to
// Linux a little in each tick, so that nobody notices.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>
#include <vtr/allocators/std_adapter.hpp>
#include <vtr/gheap/linux.hpp>

using heap = vtr::gheap::general_heap;
template <class T>
using on_heap = vtr::alloc::std_allocator<T, heap>;
using thing = std::basic_string<char, std::char_traits<char>, on_heap<char>>; // a chest, a door
using place = std::vector<thing, on_heap<thing>>;

place build(int things) {
  place made;
  for (int i = 0; i < things; ++i)
    made.emplace_back(100 + i * 7 % 1901, '.'); // 100 to 2,000 bytes
  return made;
}

void show(const char* when) {
  const auto memory = heap::stats().store;
  std::printf("%-26s %3zu MiB\n", when, (memory.held - memory.returned) >> 20);
}

int main() {
  using clock = std::chrono::steady_clock;
  const place town = build(20'000);
  place dungeon = build(300'000);
  show("town and dungeon:");

  auto next = clock::now();
  clock::duration longest{};
  for (bool closing = true; closing; std::this_thread::sleep_until(next)) {
    next += std::chrono::milliseconds(16); // 60 ticks a second
    const auto start = clock::now();
    // The players' moves would come here.
    dungeon.resize(dungeon.size() - std::min<std::size_t>(dungeon.size(), 3000));
    closing = heap::collect() != vtr::gheap::more::none || !dungeon.empty();
    longest = std::max(longest, clock::now() - start);
  }
  show("the dungeon is closed:");
  std::printf("the longest tick took %.2f ms\n",
              std::chrono::duration<double, std::milli>(longest).count());
}
```

<!-- output: examples/gheap_linux_first.out -->
```text
town and dungeon:          392 MiB
the dungeon is closed:      42 MiB
the longest tick took ... ms
```

- **Most of it goes back as you free,** without another call. Memory comes from Linux in
  pieces of 2 MiB, and a piece in which nothing is left goes back. The last 64 MiB of such
  pieces wait a second, in case the program wants them again; `collect()` then gives them
  back.
- **`collect()` does one small step,** and says when to call it again: `more::now`, as
  soon as there is time; `more::later`, in a second; `more::none`, when something was
  allocated or freed.
- **The longest tick took 0.1 to 0.2 ms** on a Ryzen 9 5950X, of the 16 that there are.
- **The town needs about 20 MiB,** and 42 are held. A thread keeps free memory between its
  blocks: up to 8 MiB, or as much as its blocks take when that is more.
- **Each thread looks after its own.** `collect()` works on the heap of the thread that
  calls it and on those of threads that have ended, so each thread that allocates much has
  to call it. [`gheap`'s
  guide](../../../libraries/core/gheap/USAGE.md#free-on-another-thread) has a program.

`allocate` and the rest of the heap's functions are in that guide, too. Link
`vtr::gheap-linux`.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## Give memory back before you sleep

A server without a tick sleeps in `poll` until there is a request. The answer of
`collect()` is how long it may:

<!-- example: examples/gheap_linux_idle.cpp#idle -->
```cpp
// Gives a little back, and says how long poll() may sleep, in milliseconds.
int before_sleeping() {
  switch (heap::collect()) {
  case vtr::gheap::more::now:
    return 0; // look for requests, and come back
  case vtr::gheap::more::later:
    return 1000;
  case vtr::gheap::more::none:
    break;
  }
  return -1; // until a request comes
}

void serve(int requests) {
  book document;
  pollfd next{.fd = requests, .events = POLLIN, .revents = 0};
  for (;;) {
    if (::poll(&next, 1, before_sleeping()) == 0)
      continue; // nobody came
    char request = 0;
    if (::read(requests, &request, 1) != 1)
      return;
    if (request == 'o') // open: 100,000 paragraphs
      for (int i = 0; i < 100'000; ++i)
        document.emplace_back(100 + i * 7 % 3901, '.');
    else                 // close
      document = book(); // clear() would keep the vector's own memory
    show(request == 'o' ? "opened:" : "closed:");
  }
}
```

<!-- output: examples/gheap_linux_idle.out -->
```text
opened:         228 MiB
closed:          42 MiB
a moment later:   0 MiB
```

Each call takes a small step, and `poll` looks for requests between two of them. It took
70 steps to give back all of a document like this one. Then the server slept without a
limit, and did not wake up for nothing. All of it is gone after two or three seconds
without a request.

**If other threads free what this one allocated,** they do not wake it, and what they free
waits until its next request. Then never sleep longer than you want that memory to wait.

## What `malloc` does

The same server with `std::string` and `std::vector` as they come, and a call of
`malloc_trim(0)` once the dungeon is closed:

<!-- example: examples/gheap_linux_malloc.cpp#trim -->
```cpp
for (int tick = 0; tick < 160; ++tick, std::this_thread::sleep_until(next)) {
  next += std::chrono::milliseconds(16);
  const auto start = clock_type::now();
  dungeon.resize(dungeon.size() - std::min<std::size_t>(dungeon.size(), 3000));
  longest = std::max(longest, clock_type::now() - start);
}
std::printf("%-26s %3ld MiB\n", "the dungeon is closed:", resident_mib());
std::printf("the longest tick took %.2f ms\n", ms(longest));

const auto start = clock_type::now();
::malloc_trim(0);
const auto took = clock_type::now() - start;
std::printf("%-26s %3ld MiB, in one step of %.0f ms\n", "after malloc_trim:", resident_mib(),
            ms(took));
```

MiB are what Linux counts as resident:

| | full | closed | after the trim | longest tick | the trim |
|---|---:|---:|---:|---:|---:|
| this heap | 389 | 39 | | 0.15 ms | |
| `malloc` | 338 | 338 | 34 | 0.27 ms | 21 ms |
| `malloc`, with the setting above | 340 | 341 | 36 | 0.20 ms | 1 ms |

These are medians of five runs ([README](README.md#memory-back-to-linux)). The setting
makes `malloc` ask for large pages of 2 MiB, as this heap does, and those are quick to
give back. It is for the whole process, and has to be there when it starts.

**When some of it stays, `malloc_trim` is better.** Here all of the dungeon goes. Had it
been built bit by bit, among things that stay, then most pieces of 2 MiB would have
something left in them, and this heap keeps those. Of 200,000 blocks here one in a hundred
stays:

<!-- output: examples/gheap_linux_frugal.out -->
```text
the ready-made heap
  all are here:          228 MiB
  one in a hundred left: 198 MiB
the frugal one
  all are here:          228 MiB
  one in a hundred left: 103 MiB
```

`malloc_trim` leaves 15 MiB of the same. The second heap is the subject of the next
section.

## Keep less in a small container

A heap made for your program gives back sooner. You derive from the system of the
ready-made one, and say what is different:

<!-- example: examples/gheap_linux_frugal.cpp#system -->
```cpp
struct frugal_system : vtr::gheap::linux_heap_system<vtr::alloc::mmap_provider> {
  static vtr::gheap::store_options options() noexcept { return {.memory_target = 64 << 20}; }
};
using frugal_heap = vtr::gheap::system_heap<frugal_system>;
```

It printed the last three lines above. While it holds more than 64 MiB, it keeps no free
memory for later, and `collect()` also gives back parts of a piece, 64 KiB at a time. That
is where its 103 MiB come from: a part with one block in it stays.

**It is a target and no limit.** Nothing is refused above it. If the program needs more
than its container may have, Linux kills it, as it does with `malloc`.

`frugal_heap` is a second heap beside `general_heap`, with memory of its own. Free a block
with the heap that it came from: the other one ends the program with
`gheap: not a block of this heap`. The remaining options are in `store_options`, in
`<vtr/gheap/store.hpp>`.

## See whether Linux gives you large pages

A program that reads all over a big table spends much of its time finding out where the
memory is. Pages of 2 MiB instead of 4 KiB save some of that, and this heap asks for them.
Linux may say no, and tells nobody. So ask:

<!-- example: examples/gheap_linux_pages.cpp#ask -->
```cpp
// How much of this process is in large pages that Linux made, and in ones set aside, in MiB.
void show_large_pages() {
  std::ifstream file("/proc/self/smaps_rollup");
  long made = 0, set_aside = 0;
  for (std::string word; file >> word;)
    if (word == "AnonHugePages:")
      file >> made;
    else if (word == "Private_Hugetlb:")
      file >> set_aside;
  std::printf("%ld MiB in large pages, %ld MiB in pages set aside\n", made >> 10, set_aside >> 10);
}
```

<!-- output: examples/gheap_linux_pages.out -->
```text
a table of 128 MiB
... MiB in large pages, ... MiB in pages set aside
```

The numbers, `...` here, depend on the machine. On ours they were 128 and 0: all of the
table is in large pages, and nobody has set any aside. If you see 0 twice, look at
`/sys/kernel/mm/transparent_hugepage/enabled`: `never` turns them off, and `madvise` and
`always` are both fine for this heap. Short of free memory in pieces of 2 MiB, Linux gives
small pages, too.

An administrator can set pages aside, so that nobody else takes them
(`/proc/sys/vm/nr_hugepages`). `vtr::gheap::hugetlb_heap` takes those first, and does
without when there are none. We have not run it on a machine that has some.

## When it goes wrong

- **The memory does not go back.** Something is left in most pieces, as above; or another
  thread allocated it, and that thread does not call `collect()`; or the program allocates
  with `malloc` after all, as every `std::string` without `on_heap` does.
- **The program ends with `gheap: ...`.** It misused a block.
  [`gheap`'s guide](../../../libraries/core/gheap/USAGE.md#when-it-goes-wrong) has the
  messages.
- **A child process hangs after `fork()`.** The heap prepares for `fork()` in the first
  call that the program makes to it. If another thread is in that very call when you fork,
  the child may wait for ever. Allocate something, once, before you start threads.
- **A child holds memory that nobody uses:** that of the threads which it does not have.
- **A real-time thread waits for ever.** The heap's lock gives way with `sched_yield`,
  which lets no thread of lower priority run. A `SCHED_FIFO` thread makes its allocations
  and its frees before it raises its priority.
- **`allocate` returns `nullptr`:** Linux refused, as it does at a limit of `ulimit -v`.
  More often it promises memory that it does not have, and kills a program once it is
  used.

## Testing your program

A heap of your own, as `frugal_heap` is, belongs to the test alone: when its `stats()` say
that `store.held` is 0 after `give_back()`, everything came back. Under AddressSanitizer
use the default `malloc`, which finds more.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Python, `git` and `g++` run on this heap in the tests of
[`malloc-shim`](../malloc-shim/README.md); no server has yet run on it for months. Its
best case is memory that comes and goes in large lots.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const auto memory = heap::stats().store;` breaks 2: what the program holds is a
  difference that one has to know. Wanted: `heap::stats().in_use`.
- `using thing = std::basic_string<char, std::char_traits<char>, on_heap<char>>; // a chest, a door`
  breaks 1: a string on this heap takes a line that few know by heart. Wanted:
  `using thing = vtr::gheap::string;`.
- `static vtr::gheap::store_options options() noexcept { return {.memory_target = 64 << 20}; }`
  breaks 3: one number takes a type of its own. Wanted:
  `using frugal_heap = vtr::gheap::linux_heap<{.memory_target = 64 << 20}>;`.
- "NUMA placement; a heap for each CPU" breaks 4: on a machine with two sockets, a
  thread's memory may be behind the other one. Wanted: memory from the thread's own
  socket.
