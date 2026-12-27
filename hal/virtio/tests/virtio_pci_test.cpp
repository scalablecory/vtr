// The PCI transport against a configuration space that does not hold together: what a
// hostile or broken device says there may not hang the probe or map memory that is not the
// device's. (The transport's other cases are in virtio_test.cpp.)
#include "deaf_page.hpp"
#include "pci_function.hpp"

#include <cstddef>
#include <cstring>
#include <initializer_list>
#include <vtr/testing/panics.hpp>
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

namespace {
// Puts one structure of `type` (1 common, 2 notify, 3 ISR, 4 device) at `offset` in the
// function's list, in the place of the good one; `extra` is the notify multiplier.
void place(one_function& fn, std::uint8_t type, std::uint32_t offset, std::uint32_t extra = 4) {
  static constexpr std::uint8_t at[] = {0x40, 0x54, 0x68, 0x7c, 0xcc};
  fn.virtio_cap(at[type - 1], at[type], type, 0, offset, 0x100, type == 2 ? extra : 0);
}
bool probes(one_function& fn) {
  mappings.clear();
  pci::device<one_function> dev(fn, {0, 3, 0});
  virtio::pci_transport t;
  return t.probe(dev, pc_bridge, &map_bar0);
}
} // namespace

TEST_CASE("virtio: the PCI transport refuses a common configuration off a 4-byte boundary") {
  for (const std::uint32_t odd : {1u, 2u, 3u}) {
    one_function fn;
    minimal_function(fn);
    place(fn, 1, odd);
    CHECK(!probes(fn));
    CHECK(!mapped_at(odd));
  }
  one_function fn;
  minimal_function(fn);
  place(fn, 1, 4);
  CHECK(probes(fn));
}

TEST_CASE("virtio: the PCI transport refuses a notification structure at an odd offset") {
  one_function fn;
  minimal_function(fn);
  place(fn, 2, 0x1001);
  CHECK(!probes(fn));
  CHECK(!mapped_at(0x1001));
  place(fn, 2, 0x1002); // 2-byte aligned: enough for a 16-bit kick
  CHECK(probes(fn));
}

TEST_CASE("virtio: the PCI transport refuses a notify multiplier the specification forbids") {
  one_function fn;
  minimal_function(fn);
  for (const std::uint32_t bad : {1u, 3u, 6u, 0xffffffffu}) {
    place(fn, 2, 0x1000, bad);
    CHECK(!probes(fn));
  }
  for (const std::uint32_t good : {0u, 2u, 4u, 0x1000u, 0x80000000u}) {
    place(fn, 2, 0x1000, good);
    CHECK(probes(fn));
  }
}

TEST_CASE("virtio: the PCI transport takes an ISR byte at any offset") {
  for (const std::uint32_t off : {0x2001u, 0x2002u, 0x2003u}) {
    one_function fn;
    minimal_function(fn);
    place(fn, 3, off);
    CHECK(probes(fn));
    CHECK(mapped_at(off));
  }
}

TEST_CASE("virtio: the PCI transport refuses a device configuration off a 4-byte boundary") {
  for (const std::uint32_t off : {0x2101u, 0x2102u, 0x2103u}) {
    one_function fn;
    minimal_function(fn);
    place(fn, 4, off);
    CHECK(!probes(fn)); // not used as if it had none, every field reading 0
    CHECK(!mapped_at(off));
  }
  one_function fn; // a device type without one
  minimal_function(fn);
  fn.virtio_cap(0x68, 0xcc, 3, 0, 0x2000, 0x10);
  CHECK(probes(fn));
}

namespace {
// Two functions in one BAR's memory: the first as minimal_function has it, the second with its
// structures 0x400 further on and no MSI-X.
struct two_functions {
  one_function first, second;
  two_functions() {
    std::memset(bar0, 0, sizeof bar0);
    mappings.clear();
    minimal_function(first);
    minimal_function(second);
    place(second, 1, 0x0400);
    place(second, 2, 0x1400);
    place(second, 3, 0x2400);
    second.virtio_cap(0x7c, 0, 4, 0, 0x2500, 0x100); // the list ends before MSI-X
  }
  static bool probe(virtio::pci_transport& t, one_function& fn) {
    pci::device<one_function> dev(fn, {0, 3, 0});
    return t.probe(dev, pc_bridge, &map_bar0);
  }
};
bool set_up(virtio::pci_transport& t) {
  return t.setup_queue(0, 4, dma_addr{0}, dma_addr{0}, dma_addr{0}, virtio::no_vector);
}
unsigned at(std::size_t offset) { return std::to_integer<unsigned>(bar0[offset]); }
} // namespace

TEST_CASE("virtio: a PCI transport that probes a second device drives that one") {
  two_functions fns;
  virtio::pci_transport t;
  REQUIRE(two_functions::probe(t, fns.first));
  CHECK(t.set_msix(0, dma_addr{0xfee00000}, 0x30));
  REQUIRE(two_functions::probe(t, fns.second));
  bar0[0x2400] = std::byte{1}; // the second's interrupt status, and its configuration
  bar0[0x2500] = std::byte{7};
  bar0[0x2000] = bar0[0x2100] = std::byte{0xee};
  t.set_status(virtio::status::acknowledge);
  CHECK_EQ(at(0x400 + 20), unsigned{virtio::status::acknowledge});
  CHECK_EQ(at(20), 0u);
  CHECK_EQ(unsigned{t.isr()}, 1u);
  CHECK_EQ(unsigned{t.config8(0)}, 7u);
  REQUIRE(set_up(t));
  bar0[0x1000] = bar0[0x1400] = std::byte{0xff};
  t.notify(0);
  CHECK_EQ(at(0x1400), 0u);
  CHECK_EQ(at(0x1000), 0xffu);
  // It has no MSI-X, so the first one's table is not written.
  const unsigned before = at(0x2800 + 8);
  CHECK(!t.set_msix(0, dma_addr{0xfee00000}, 0x31));
  CHECK_EQ(at(0x2800 + 8), before);
}

TEST_CASE("virtio: a PCI transport whose second device is refused has none") {
  two_functions fns;
  virtio::pci_transport t;
  REQUIRE(two_functions::probe(t, fns.first));
  place(fns.second, 2, 0x1401); // no usable notification structure, but a common one
  CHECK(!two_functions::probe(t, fns.second));
  bar0[20] = bar0[0x400 + 20] = std::byte{0x0f};
  CHECK(!t.reset()); // which is how a driver's init begins
  CHECK_EQ(at(20), 0x0fu);
  CHECK_EQ(at(0x400 + 20), 0x0fu);
  CHECK(!t.set_msix(0, dma_addr{0xfee00000}, 0x30));
}

TEST_CASE("virtio: a PCI transport's find takes the bus away, and needs registers with addresses") {
  one_function fn;
  minimal_function(fn);
  fn.cfg[1] |= pci::cmd::bus_master; // whoever had it before left it running
  pci::device<one_function> dev(fn, {0, 3, 0});
  virtio::pci_transport t;
  REQUIRE(t.find(dev, pc_bridge, &map_bar0));
  CHECK_EQ(fn.cfg[1] & pci::cmd::bus_master, 0u);
  CHECK((fn.cfg[1] & pci::cmd::memory) != 0);
  CHECK((fn.cfg[1] & pci::cmd::intx_disable) != 0);

  fn.cfg[1] = 1u << 20;
  fn.cfg[4] = 0; // pulled out, and back
  mappings.clear();
  CHECK(!t.find(dev, pc_bridge, &map_bar0));
  CHECK(mappings.empty());
  CHECK_EQ(fn.cfg[1] & pci::cmd::memory, 0u); // or it answers at address 0
}

// UEFI firmware puts QEMU's BAR 4 at 0x8'0000'0000 on a processor with 39 address bits. The 8 in
// its upper half looks like a BAR of its own that has no address.
TEST_CASE("virtio: a PCI transport's find takes a 64-bit BAR's upper half for no BAR") {
  one_function fn;
  minimal_function(fn);
  fn.wide_bar4 = true;
  fn.cfg[8] = 0xc;
  fn.cfg[9] = 0x8;
  pci::device<one_function> dev(fn, {0, 3, 0});
  virtio::pci_transport t;
  CHECK(t.find(dev, pc_bridge, &map_bar0));
  CHECK_EQ(fn.cfg[9], 0x8u);

  fn.cfg[9] = 0; // the whole of BAR 4 lost its address
  CHECK(!t.find(dev, pc_bridge, &map_bar0));
}

TEST_CASE("virtio: a PCI transport counts the map failures of its last probe") {
  two_functions fns;
  virtio::pci_transport t;
  fns.first.cfg[0xd0 / 4] = 0x3fd0; // an MSI-X table past the BAR
  REQUIRE(two_functions::probe(t, fns.first));
  CHECK_EQ(t.map_failures(), 1u);
  REQUIRE(two_functions::probe(t, fns.second));
  CHECK_EQ(t.map_failures(), 0u);
}

TEST_CASE("virtio: a PCI transport is not probed under a queue, and is after a reset") {
  two_functions fns;
  virtio::pci_transport t;
  REQUIRE(two_functions::probe(t, fns.first));
  REQUIRE(set_up(t));
  CHECK(vtr::testing::panics([&] { (void)two_functions::probe(t, fns.second); }));
  REQUIRE(t.reset());
  CHECK(two_functions::probe(t, fns.second));
}

#ifdef VTR_VIRTIO_DEAF_PAGE
TEST_CASE("virtio: a PCI function that left the bus is not reset, but its memory is free") {
  two_functions fns;
  virtio::pci_transport t;
  REQUIRE(two_functions::probe(t, fns.first));
  REQUIRE(set_up(t));
  {
    virtio::testing::deaf_page left(bar0, virtio::status::absent);
    CHECK(!t.reset()); // so that an init fails
    CHECK_EQ(unsigned{t.status()}, unsigned{virtio::status::absent});
    CHECK(virtio::stop_device(t));
  }
  CHECK(two_functions::probe(t, fns.second)); // no queue is left to protect
}

TEST_CASE("virtio: a PCI function that is only slow to come back is waited for") {
  two_functions fns;
  virtio::pci_transport t;
  REQUIRE(two_functions::probe(t, fns.first));
  REQUIRE(set_up(t));
  virtio::testing::deaf_page slow(bar0, virtio::status::absent, 50);
  CHECK(t.reset());
}

TEST_CASE("virtio: a PCI function that is there and does not reset keeps its queues") {
  two_functions fns;
  virtio::pci_transport t;
  REQUIRE(two_functions::probe(t, fns.first));
  REQUIRE(set_up(t));
  {
    virtio::testing::deaf_page there(bar0, 0x0f); // DRIVER_OK, whatever is written
    CHECK(!virtio::stop_device(t));
  }
  CHECK(vtr::testing::panics([&] { (void)two_functions::probe(t, fns.second); }));
  REQUIRE(t.reset());
}
#endif

TEST_CASE("virtio: the PCI transport takes the aligned one of two structures of a type") {
  // The misplaced one comes first, or last.
  for (const std::uint8_t type : std::initializer_list<std::uint8_t>{1, 2, 4})
    for (const bool first : {true, false}) {
      one_function fn;
      minimal_function(fn);
      const std::uint32_t good = 0x3000, bad = 0x3201;
      place(fn, type, first ? bad : good);
      fn.cfg[0x34 / 4] = first ? 0x40 : 0xa0;
      if (first) { // the other after the last
        fn.virtio_cap(0x7c, 0xa0, 4, 0, type == 4 ? bad : 0x2100, 0x100);
        fn.virtio_cap(0xa0, 0xcc, type, 0, good, 0x100, type == 2 ? 4 : 0);
      } else { // before the first
        fn.virtio_cap(0xa0, 0x40, type, 0, bad, 0x100, type == 2 ? 4 : 0);
      }
      CHECK(probes(fn));
      CHECK(mapped_at(good));
      CHECK(!mapped_at(bad));
    }
}

TEST_CASE("virtio: a misplaced structure the PCI transport does not use refuses nothing") {
  // PCI access, shared memory, vendor data.
  for (const std::uint8_t type : std::initializer_list<std::uint8_t>{5, 8, 9}) {
    one_function fn;
    minimal_function(fn);
    fn.virtio_cap(0x7c, 0xa0, 4, 0, 0x2100, 0x100);
    fn.virtio_cap(0xa0, 0xcc, type, 0, 0x3001, 0x100, 3);
    CHECK(probes(fn));
    CHECK(!mapped_at(0x3001));
  }
}
