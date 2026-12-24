# core-cache: memory for each core, sent home when another core frees it

One core takes in packets, another works on them and frees them. Each packet is memory of
the first core that the second one gives back, and the two must not wait for each other.
Here each core has a part of a region that you provide, and takes from it without locks or
atomic operations. What another core frees is sent home in batches.

Few programs need this. vtr's [`default_pool`](../allocators/USAGE.md) does the same for
any number of threads with nothing to call, and is about as fast. Come here when each
core's memory must have a fixed size, or must lie in a certain place, such as the memory
next to its processor. No program in this repository uses it yet.

## A first program

A million packets, on 256 KiB:

<!-- example: examples/core_cache_example.cpp -->
```cpp
// One core takes in a million packets, another works on them and frees them, and both live on
// the same 256 KiB.
#include <cstdio>
#include <new>
#include <thread>
#include <vtr/core-cache/core_cache.hpp>
#include <vtr/sync/rings.hpp>

struct packet {
  unsigned number;
  char bytes[100];
};
constexpr unsigned packets = 1'000'000;

using memory = vtr::core_cache::core_heaps<2>; // for two cores
using mailbox = vtr::sync::spsc_ring<packet*, 64>;

void take_in(memory::cache& mine, mailbox& out) {
  for (unsigned number = 0; number < packets;) {
    void* place = mine.allocate(sizeof(packet));
    if (place == nullptr) { // the other core has them all
      if (mine.collect() == 0)
        std::this_thread::yield();
      continue;
    }
    packet* next = new (place) packet{number++, {}};
    while (!out.try_push(next))
      std::this_thread::yield();
  }
}

unsigned long long work_on(memory::cache& mine, mailbox& in) {
  unsigned long long sum = 0;
  for (unsigned done = 0; done < packets;) {
    const std::size_t taken = in.drain([&](packet*&& next) noexcept {
      sum += next->number;
      mine.deallocate(next); // the other core's: it goes back in batches of 32
    });
    done += static_cast<unsigned>(taken);
    if (taken == 0) { // nothing to do: a good time to send back what is left
      (void)mine.flush();
      std::this_thread::yield();
    }
  }
  return sum;
}

int main() {
  alignas(64) static std::byte region[256 * 1024];
  static memory heaps(region);
  static mailbox box;
  std::jthread network([] { take_in(heaps.on(0), box); });
  const unsigned long long sum = work_on(heaps.on(1), box);
  network.join();
  const auto& taken = heaps.on(0).stats();
  std::printf("%llu packets of %zu bytes, sum %llu\n",
              static_cast<unsigned long long>(taken.allocations), sizeof(packet), sum);
}
```

<!-- output: examples/core_cache_example.out -->
```text
1000000 packets of 104 bytes, sum 499999500000
```

`allocate` gives raw memory, so the packet is made in it with `new (place)`. `on(i)` is
the cache of core `i`, and only one thread at a time may use it: here the first thread has
`on(0)`, the second `on(1)`. If both run on one processor, the program is slower and still
right. The region is cut into equal parts, one for each core, so in this program the half
of core 1 is never used. The mailbox is a [ring](../sync/USAGE.md) with one writer and one
reader. A core has two duties when it
has nothing else to do: `flush()` sends what it freed for others, and `collect()` takes
back what others freed for it. When `flush()` returns false, the other core has no room
for more just now: nothing is lost, call it again later. A thread that ends early calls it
until it returns true. Link `vtr::core-cache`.

A block takes the next power of two from 16 to 4096 bytes, and 16 bytes more: a packet of
104 bytes takes 144. Here is what one cost from `allocate` on one core to `deallocate` on
the other, on a Ryzen 9 5950X that had other work to do
([the program](../../../research/core-cache/handover.cpp)):

| Memory from | Nanoseconds a packet |
|---|---|
| `core_heaps` | 33 to 37 |
| `default_pool` | 39 to 44 |
| `malloc` (glibc) | 58 to 73 |

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Is everything back?

`stats().live_bytes` says what a core has lent and not got back, so at the end it finds a
leak. Blocks may still be on their way then; bring them home first:

<!-- example: examples/core_cache_left.cpp#home -->
```cpp
// Brings every freed block back to its core. No other thread may use the heaps any more.
void bring_home(memory& heaps) {
  for (bool moving = true; moving;) {
    moving = false;
    for (std::size_t core = 0; core < 2; ++core)
      moving |= !heaps.on(core).flush(); // no room at the owner's: again, after it collects
    for (std::size_t core = 0; core < 2; ++core)
      moving |= heaps.on(core).collect() != 0;
  }
}
```

First every core sends, then every core collects. Core by core, the loop can end too soon:
core 0 collects nothing, only then does core 1 send, and nobody looks again.

<!-- example: examples/core_cache_left.cpp#count -->
```cpp
void report(const char* when, memory& heaps) {
  for (std::size_t core = 0; core < 2; ++core)
    std::printf("%s: core %zu has lent %llu bytes\n", when, core,
                static_cast<unsigned long long>(heaps.on(core).stats().live_bytes));
}

int main() {
  alignas(64) static std::byte region[64 * 1024];
  static memory heaps(region);
  void* first = heaps.on(0).allocate(104);
  void* second = heaps.on(0).allocate(104);
  void* forgotten = heaps.on(0).allocate(104);
  heaps.on(1).deallocate(first);
  heaps.on(1).deallocate(second);
  report("freed", heaps);
  bring_home(heaps);
  report("home", heaps);
  heaps.on(0).deallocate(forgotten);
  report("found it", heaps);
}
```

<!-- output: examples/core_cache_left.out -->
```text
freed: core 0 has lent 384 bytes
freed: core 1 has lent 0 bytes
home: core 0 has lent 128 bytes
home: core 1 has lent 0 bytes
found it: core 0 has lent 0 bytes
found it: core 1 has lent 0 bytes
```

Three packets were lent, 128 bytes each without their 16. One was still missing when the
others were home. `region` and `heaps` must live until the last block is back.

## When it goes wrong

**`allocate` returns `nullptr`.** The core's part is used up, or you asked for more than
4096 bytes, or for an alignment above 16. `stats().refused` counts these. For the first,
collect and try again, as `take_in` does, but only where the other core is sure to free
something: with a full mailbox and nobody reading, that loop never ends.

**A core runs out although there is free memory.** There are three ways to get there:

- The other core frees and never calls `flush()`. It then keeps up to 31 blocks for each
  core, and more when the owner does not call `collect()`.
- One core lends more than the other: the parts are equal, and none is moved.
- The sizes changed. A block freed at one size serves only that size again, so a core that
  once had only small blocks may have no room for a large one.

**A pointer from outside the region** ends the program with `vtr panic: assertion failed`.
So does **a block freed twice**, unless it was lent again in between: then somebody else
loses it, and nothing says so.

Two threads that use one `on(i)` are not noticed at all: the free lists break. Run your
tests with ThreadSanitizer, which reports it.

## Testing your program

One thread may play all the cores, one call after another, as the program above does. Then
the order is the same in each run, and you can test what happens when a core runs out:
give the heaps a small region. 288 bytes for each core hold two of these packets, and the
third `allocate` returns `nullptr`.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It does what it says under four threads and ThreadSanitizer. It does not fit into the rest
of a program yet, and nobody has used it in one.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `packet* next = new (place) packet{number++, {}};` breaks 1: an object has to be made by
  hand in raw memory. Wanted: `auto next = heaps.on(0).make<packet>(number++);`, a pointer
  that gives itself back.
- `std::jthread network([] { take_in(heaps.on(0), box); });` breaks 2: nothing checks that
  a cache stays with one thread. Wanted: `heaps.here()`, by the processor or the thread
  that is running.
- `for (bool moving = true; moving;) {` breaks 1: each program writes this loop, and the
  obvious one is wrong. Wanted: `heaps.bring_home();`.
- "Spans do not rebalance" breaks 4: one core can run out while another has room. Wanted:
  a part of the region that goes to whoever needs it.
