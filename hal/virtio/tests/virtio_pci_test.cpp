// The PCI transport against a configuration space that does not hold together: what a
// hostile or broken device says there may not hang the probe or map memory that is not the
// device's. (The transport's other cases are in virtio_test.cpp.)
#include "pci_function.hpp"

#include <vtr/testing/testing.hpp>
#include <vtr/virtio/pci_transport.hpp>

using namespace vtr;
using namespace vtr::virtio::testing::pci_fn;

TEST_CASE("virtio: the PCI transport's probe ends on a capability list that loops") {
  // The device stops answering after far more reads than a probe needs, so a walk without
  // a bound fails the count below instead of hanging.
  static constexpr unsigned patience = 100'000;
  struct looping_function : one_function {
    unsigned reads = 0;
    std::uint32_t read32(pci::address a, std::uint16_t off) {
      return ++reads > patience ? 0xffffffffu : one_function::read32(a, off);
    }
  };
  static looping_function fn;
  minimal_function(fn);
  fn.virtio_cap(0x7c, 0x40, 4, 0, 0x2100, 0x100); // the last structure links to the first
  mappings.clear();
  pci::device<looping_function> dev(fn, {0, 3, 0});
  virtio::pci_transport t;
  CHECK(t.probe(dev, pc_bridge, &map_bar0)); // every structure was found on the way
  CHECK(fn.reads < patience);
}

TEST_CASE("virtio: the PCI transport does not map an MSI-X table that ends past its BAR") {
  static one_function fn;
  minimal_function(fn);
  fn.cfg[0xd0 / 4] = 0x3fd0; // four entries end at 0x4010; the BAR, at 0x4000
  mappings.clear();
  pci::device<one_function> dev(fn, {0, 3, 0});
  virtio::pci_transport t;
  CHECK(t.probe(dev, pc_bridge, &map_bar0)); // used without MSI-X
  CHECK(!mapped_at(0x3fd0));
  CHECK_EQ(t.map_failures(), 1u);
  CHECK(!t.set_msix(0, vtr::dma_addr{0xfee00000}, 0x30));
  CHECK_EQ(fn.cfg[0xcc / 4] >> 31, 0u); // MSI-X left disabled
}
