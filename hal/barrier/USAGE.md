# barrier: a device never sees the doorbell before the packet

A network card reads packets from memory by itself. The driver writes a packet, writes
"this one is yours", and rings the card's doorbell. An Arm or RISC-V processor may let
those three arrive in another order, and then, once in a million packets, the card sends
what was in that memory before. One line between them forbids it.

**You need this only if you write a driver** for a device that reads or writes memory by
itself (DMA). The drivers of this repository have their barriers inside. Between two
threads or two cores the right thing is `std::atomic`, not this; and on a board whose
caches the device does not see, the memory has to be mapped for it too, which is
`noncoherent_dma`'s work in [`aarch64`](../aarch64/USAGE.md).

## What you get

Three functions in one header, without state, each one instruction or none:

| Between | and | call |
|---|---|---|
| what the device will read | the word or the doorbell that gives it to the device | `dma_wmb()` |
| the word that says "done" | what the device wrote | `dma_rmb()` |
| a write | a read that decides what to do next | `dma_mb()` |

**A C++ fence is not the same.** `std::atomic_thread_fence` puts the processor's cores in
order. On a 64-bit Arm chip a device is outside that circle, and the instruction is
another one.

They work on 64-bit Arm, x86-64, RISC-V and 32-bit Arm, with GCC and Clang.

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

void send(descriptor& slot, const char* packet, std::uint32_t length) {
  slot.address = reinterpret_cast<std::uintptr_t>(packet);
  slot.length = length;
  vtr::barrier::dma_wmb(); // the packet, before the word that gives it away
  slot.state = for_card;
  vtr::barrier::dma_wmb(); // that word, before the doorbell
  ring_doorbell();
}

void collect(descriptor& slot) {
  if (slot.state != sent)
    return;
  vtr::barrier::dma_rmb(); // the word that says "done", before what the card wrote
  std::printf("driver: on the wire for %u us\n", static_cast<unsigned>(slot.wire_time));
  slot.state = free_slot;
}

int main() {
  send(ring[0], "temperature 21.5", 16);
  send(ring[1], "door open", 9);
  collect(ring[0]);
  collect(ring[1]);
}
```

<!-- output: examples/barrier_ring.out -->
```text
card: temperature 21.5
card: door open
driver: on the wire for 12 us
driver: on the wire for 7 us
```

This program would print the same without its barriers: the card is a function here, and
nothing is out of order. That is the trouble with a forgotten barrier, and on a PC it is
nearly always so. So there is a way to find some of them.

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

It finds a doorbell with no `dma_wmb()` or `dma_mb()` at all before it. It does not find a
missing `dma_rmb()`, nor the first of two `dma_wmb()` before one doorbell: read those
places twice.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

Nine drivers here use it, and a test reads the instructions that Clang makes of the
barriers. No real board has run them yet, and QEMU cannot show a wrong one.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "A missing `dma_rmb` is caught by no test" breaks 2: the mistake shows as wrong data,
  now and then, on a real board. Wanted: a test that finds it.
