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
