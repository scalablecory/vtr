// A one-descriptor ring handed to a device the way every vtr driver does it (decision
// 0095): the descriptor body, dma_wmb, the ownership word, dma_wmb, the doorbell; then,
// once the device marks it done, dma_rmb before reading what it wrote. The "device" here
// is a function called at the doorbell, so the example runs anywhere.
#include <cstdint>
#include <cstdio>
#include <vtr/barrier/dma.hpp>

namespace {
struct descriptor {
  volatile std::uint64_t address;
  volatile std::uint32_t length;
  volatile std::uint32_t flags; // bit 0: the device owns it; bit 1: done
};
descriptor ring[1];
std::uint32_t payload = 0x1234;

void device_doorbell() { // reads what was handed over, writes back
  descriptor& d = ring[0];
  if ((d.flags & 1) && d.address != 0 && d.length == sizeof payload)
    d.flags = 2; // done, ownership back
}
} // namespace

int main() {
  descriptor& d = ring[0];
  d.address = reinterpret_cast<std::uintptr_t>(&payload);
  d.length = sizeof payload;
  vtr::barrier::dma_wmb(); // the body before the ownership word
  d.flags = 1;
  vtr::barrier::dma_wmb(); // the ownership word before the doorbell
  device_doorbell();
  if (!(d.flags & 2))
    return 1;
  vtr::barrier::dma_rmb(); // the done bit before the rest of the write-back
  std::printf("descriptor completed: %u bytes at %#llx\n", static_cast<unsigned>(d.length),
              static_cast<unsigned long long>(d.address));
  return 0;
}
