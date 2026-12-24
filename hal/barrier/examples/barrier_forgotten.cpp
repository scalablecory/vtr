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
