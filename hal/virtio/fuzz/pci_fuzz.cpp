// Fuzz target: the PCI transport's probe over a hostile configuration space, then every
// access the drivers make through what it found. No access may leave BAR 0's memory
// (AddressSanitizer: it is a heap block of the BAR's size) or be off its natural boundary
// (on Arm, a fault), and the probe ends. UndefinedBehaviorSanitizer does not check a
// volatile access's alignment, so the target finds out itself where the structures are,
// from what the accesses read and write.
//
// Input: the function's 256 bytes of configuration space, but for BAR 0, which stays where
// pci_function.hpp has it, then BAR 0's contents from offset 0 (what the input does not
// reach is zero).
#include "pci_function.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <vtr/virtio/pci_transport.hpp>

using namespace vtr;
using namespace vtr::virtio::testing::pci_fn;

namespace {
constexpr std::size_t config_bytes = 256, bar_bytes = 0x4000;
constexpr std::uint16_t kicked = 0xa5a5; // a queue index with no zero byte

void require(bool holds) {
  if (!holds)
    std::abort();
}

// Aborts if a register of the transport `t` over `bar` is off its boundary. `kicked` is set
// up.
void check_boundaries(virtio::pci_transport& t, std::byte* bar) {
  // Each byte says its own address modulo 4.
  for (std::size_t i = 0; i < bar_bytes; ++i)
    bar[i] = static_cast<std::byte>(i % 4);
  require(t.status() == 0);   // offset 20 of the common configuration
  require(t.config8(0) == 0); // 0 too where there is none
  // A kick writes two bytes, or none past the structure.
  std::memset(bar, 0, bar_bytes);
  t.notify(kicked);
  const auto* end = bar + bar_bytes;
  require(
      (std::find_if(bar, bar + bar_bytes, [](std::byte b) { return b != std::byte{0}; }) - end) %
          2 ==
      0);
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  one_function fn;
  std::memcpy(fn.cfg, data, std::min(size, config_bytes));
  fn.cfg[4] = bar_base;
  auto memory = std::make_unique<std::uint64_t[]>(bar_bytes / 8);
  auto* bar = reinterpret_cast<std::byte*>(memory.get());
  if (size > config_bytes)
    std::memcpy(bar, data + config_bytes, std::min(size - config_bytes, bar_bytes));
  // Only BAR 0 has memory behind it; a range that starts there must end there.
  const auto map = [&](phys_addr phys, std::uint64_t length) -> void* {
    if (phys.value < bar_base || phys.value >= bar_base + bar_bytes)
      return nullptr;
    if (length > bar_base + bar_bytes - phys.value)
      std::abort();
    return bar + (phys.value - bar_base);
  };
  pci::device<one_function> dev(fn, {0, 3, 0});
  virtio::pci_transport t;
  if (!t.probe(dev, pc_bridge, map))
    return 0;
  (void)t.reset();
  t.set_driver_features(t.device_features());
  // One more queue than the transport keeps.
  for (const std::uint16_t q : std::initializer_list<std::uint16_t>{0, 1, kicked, 3}) {
    (void)t.queue_max(q);
    (void)t.setup_queue(q, 8, dma_addr{0x1000}, dma_addr{0x2000}, dma_addr{0x3000}, q);
    t.enable_queue(q);
    t.notify(q);
  }
  (void)t.set_config_vector(0);
  for (unsigned off = 0; off < 80; ++off) {
    (void)t.config8(static_cast<std::uint16_t>(off));
    if (off % 2 == 0)
      (void)t.config16(static_cast<std::uint16_t>(off));
    if (off % 4 == 0)
      (void)t.config32(static_cast<std::uint16_t>(off));
  }
  (void)t.config_generation();
  (void)t.isr();
  t.set_status(t.status());
  (void)t.set_msix(0, dma_addr{0xfee00000}, 0x30);
  check_boundaries(t, bar);
  return 0;
}
