// A network card reads packets from memory by itself, but it can reach the first GiB only,
// and to the card that starts at 0xc0000000.
#include <cinttypes>
#include <cstdio>
#include <vtr/core/address.hpp>

// guide: send
struct network_card {
  vtr::address_window<vtr::phys_addr, vtr::dma_addr> memory; // what it can reach

  bool send(vtr::phys_addr packet, unsigned bytes) {
    const auto seen = memory.translate(packet, bytes);
    if (!seen)
      return false; // the caller copies the packet to where the card can read it
    start(*seen, bytes);
    return true;
  }

  // Stands in for the card's registers.
  void start(vtr::dma_addr packet, unsigned bytes) {
    std::printf("the card reads %u bytes at 0x%" PRIx64 "\n", bytes, packet.value);
  }
};
// guide: end

int main() {
  // guide: use
  network_card card{
      {.from = vtr::phys_addr{0}, .to = vtr::dma_addr{0xc000'0000}, .size = 1u << 30}};
  for (const auto packet : {vtr::phys_addr{0x0123'4000}, vtr::phys_addr{0x3fff'ff00}})
    if (!card.send(packet, 1'500))
      std::printf("the packet at 0x%" PRIx64 " has to be copied first\n", packet.value);
  // guide: end
}
