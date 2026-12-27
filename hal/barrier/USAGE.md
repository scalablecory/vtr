# barrier: memory in order, so that no device sees the doorbell before the packet

A network card reads packets from memory by itself. The driver writes a packet, writes
"this one is yours", and rings the card's doorbell. An Arm or RISC-V processor may let
those three arrive in another order, and then, now and again, the card sends what was in
that memory before. One line between them forbids it.

**You need this only if you write a driver** for a device that reads or writes memory by
itself (DMA). The drivers of this repository have their barriers inside. Between two
threads or two cores the right thing is `std::atomic`, not this.

**It is not enough on a board whose device does not see the processor's caches,** a
Raspberry Pi for one. The device then reads old memory, in whatever order you write. For a
buffer, `noncoherent_dma` in [`aarch64`](../aarch64/USAGE.md) brings the memory and the
cache together, each time the buffer is handed over. A ring that both sides use all the
time, as below, needs memory without a cache, and nothing here provides that: this page's
ring is for boards where the hardware keeps the two together.

## What you get

Three functions in one header, without state:

| Between | and | call |
|---|---|---|
| writing what the device will read | writing the word or the doorbell that gives it away | `dma_wmb()` |
| reading the word that says "done" | reading what the device wrote | `dma_rmb()` |
| reading a buffer | writing the word that gives it back to the device | `dma_rmb()` |
| writing "wake me for the next one" | looking once more whether there is one | `dma_mb()` |

Each is one instruction. On x86-64 the first two are none, because that processor keeps
these orders by itself. The compiler could still change them, and all three forbid that
too, so the packet's own bytes need no `volatile`.

**A C++ fence is not the same.** On 64-bit Arm `std::atomic_thread_fence` orders memory
only for the processor's cores, not for a device; that takes another instruction.
`volatile` alone keeps the compiler in order, and not the processor.

**A barrier puts things in order; it does not wait until they have arrived.** If you tell
a device to stop, and then reuse its buffer or cut its power, first read one of its
registers. The answer comes after what you wrote before; what a stopped device still does,
its manual says.

They are written for 64-bit Arm, x86-64, RISC-V and 32-bit Arm, with GCC and Clang.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## What then works

Two packets through a ring of descriptors, with a function in the card's place:

<!-- example: examples/barrier_ring.cpp -->
```cpp
// A driver hands packets to a network card, which reads them from memory by itself.
#include <array>
#include <cstdint>
#include <cstdio>
#include <vtr/barrier/dma.hpp>

// One packet, in a ring that the driver and the card share.
struct descriptor {
  volatile std::uint64_t address;
  volatile std::uint32_t length;
  volatile std::uint32_t wire_time; // the card fills this in: microseconds
  volatile std::uint32_t state;
};
enum : std::uint32_t { free_slot, for_card, sent };

std::array<descriptor, 4> ring{};

// The bench: a card that looks at the ring when its doorbell rings. A real one is a chip,
// works while the program runs, and gets a physical address.
void ring_doorbell() {
  for (descriptor& slot : ring) {
    if (slot.state != for_card)
      continue;
    std::printf("card: %.*s\n", static_cast<int>(slot.length),
                reinterpret_cast<const char*>(static_cast<std::uintptr_t>(slot.address)));
    slot.wire_time = slot.length * 8 / 10; // at 10 Mbit/s
    slot.state = sent;
  }
}

// False while the slot is still in use: writing into it then changes what the card reads.
bool send(descriptor& slot, const char* packet, std::uint32_t length) {
  if (slot.state != free_slot)
    return false;
  slot.address = reinterpret_cast<std::uintptr_t>(packet);
  slot.length = length;
  vtr::barrier::dma_wmb(); // the packet, before the word that gives it away
  slot.state = for_card;
  vtr::barrier::dma_wmb(); // that word, before the doorbell
  ring_doorbell();
  return true;
}

void collect(descriptor& slot) {
  if (slot.state != sent) // not yet: ask again later
    return;
  vtr::barrier::dma_rmb(); // the word that says "done", before what the card wrote
  std::printf("driver: on the wire for %u us\n", static_cast<unsigned>(slot.wire_time));
  slot.state = free_slot;
}

int main() {
  if (!send(ring[0], "temperature 21.5", 16) || !send(ring[1], "door open", 9))
    return 1;
  if (!send(ring[0], "door closed", 11)) // nobody has collected this slot yet
    std::puts("driver: slot 0 is in use");
  collect(ring[0]);
  collect(ring[1]);
}
```

<!-- output: examples/barrier_ring.out -->
```text
card: temperature 21.5
card: door open
driver: slot 0 is in use
driver: on the wire for 12 us
driver: on the wire for 7 us
```

`collect` returns without a word while the card is not done. Here the card is a function
and is always done; a real one is not, so your program asks again, or an interrupt tells
it when.

To receive, give the card empty buffers in the same way, and take them back as `collect`
does. Before a buffer that you have read goes to the card again, call `dma_rmb()` once
more. `collect` needs none there: its slot goes back to the driver, not to the card.

This program would print the same without its barriers: the card is a function here, and
nothing is out of order. That is the trouble with a forgotten barrier: a test on a PC
passes without it. So there is a way to find some of them.

### A test that finds a forgotten barrier

With `VTR_BARRIER_TRACE` defined the barriers count themselves, and a `doorbell_check` in
your model of the device says whether one came since the last doorbell:

<!-- example: examples/barrier_forgotten.cpp -->
```cpp
// A test of a driver on a PC, which finds the barrier that the driver forgot.
#define VTR_BARRIER_TRACE // in every file of the test, and never in the product
#include <cstdint>
#include <cstdio>
#include <vtr/barrier/dma.hpp>

// The bench: a card's doorbell, which knows whether a barrier came before it.
struct card {
  vtr::barrier::doorbell_check stores;
  void ring_doorbell() {
    std::puts(stores.ordered() ? "doorbell: in order" : "doorbell: a barrier is missing");
  }
};

volatile std::uint32_t for_card; // shared with the card

void send(card& nic) {
  for_card = 1;
  vtr::barrier::dma_wmb();
  nic.ring_doorbell();
}

void send_again(card& nic) {
  for_card = 1;
  nic.ring_doorbell(); // the bug
}

int main() {
  card nic;
  send(nic);
  send_again(nic);
}
```

<!-- output: examples/barrier_forgotten.out -->
```text
doorbell: in order
doorbell: a barrier is missing
```

Call `ordered()` once for each doorbell: it says whether a `dma_wmb()` or a `dma_mb()` ran
anywhere since the call before. So it does not find that one of two is missing, as in the
first program's `send`, and never a missing `dma_rmb()`. Read those places twice.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

Nine drivers here use it, and a test reads the instructions that Clang makes of the
barriers for x86-64, both kinds of Arm and 32-bit RISC-V; what GCC makes, and Clang for
64-bit RISC-V, no test reads. No real board has run the barriers yet, and QEMU cannot show
a wrong one.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "A missing `dma_rmb` is caught by no test" breaks 2: the mistake shows as wrong data,
  now and then, on a real board. Wanted: a test that finds it.
