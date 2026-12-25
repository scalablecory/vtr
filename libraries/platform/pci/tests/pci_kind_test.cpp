// What a device says of itself, by name: its kind, its bus numbers, its interrupts; the scan
// from another first bus; and a topology on the caller's memory.
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vtr/pci/host.hpp>
#include <vtr/pci/testing/sim_config.hpp>
#include <vtr/pci/topology.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using pci::kind;
using namespace std::string_literals;

namespace {
using sim = pci::testing::sim_config<6>;
constexpr std::size_t none = sim::none;
} // namespace

TEST_CASE("pci kind: a name fits what it says, and leaves the rest open") {
  constexpr kind disk{0x010802}, card{0x020000}, odd{0x018000};
  CHECK(disk.is(kind::nvme));
  CHECK(disk.is(kind::storage));
  CHECK(disk.is(kind::any));
  CHECK(!disk.is(kind::ahci));
  CHECK(!disk.is(kind::network));
  CHECK(!kind{0x010801}.is(kind::nvme)); // another interface
  CHECK(kind{0x010100}.is(kind::ide));
  CHECK(kind{0x01018a}.is(kind::ide)); // each interface of it
  CHECK(card.is(kind::ethernet));
  CHECK(!kind{0x028000}.is(kind::ethernet));
  CHECK(kind{0x028000}.is(kind::network));
  CHECK(odd.is(kind::storage));
  // A name is not one of the narrower ones that it leaves open.
  CHECK(!kind::storage.is(kind::nvme));
  CHECK(!kind::storage.is(kind::scsi));
  CHECK(kind::nvme.is(kind::storage));
  CHECK(kind::nvme.is(kind::nvme));
}

TEST_CASE("pci kind: the narrowest name that fits is the text") {
  const auto text = [](std::uint32_t code) { return std::string_view(describe(kind{code})); };
  CHECK_EQ(text(0x010802), "NVMe disk");
  CHECK_EQ(text(0x010601), "SATA controller");
  CHECK_EQ(text(0x018000), "storage");
  CHECK_EQ(text(0x020000), "Ethernet card");
  CHECK_EQ(text(0x028000), "network card");
  CHECK_EQ(text(0x060400), "PCI bridge");
  CHECK_EQ(text(0x060401), "PCI bridge");
  CHECK_EQ(text(0x068000), "bridge");
  CHECK_EQ(text(0x0c0330), "USB controller (xHCI)");
  CHECK_EQ(text(0x0c0300), "USB controller (UHCI)");
  CHECK_EQ(text(0x0c0340), "USB controller");
  CHECK_EQ(text(0x0c0500), "device of another kind");
  CHECK_EQ(text(0xffffff), "device of another kind");
  CHECK_EQ(std::string_view(describe(kind::storage)), "storage");
  CHECK_EQ(describe(pci::interrupt_kind::msix) + " "s + describe(pci::interrupt_kind::msi) + " " +
               describe(pci::interrupt_kind::none),
           "MSI-X MSI none");
}

TEST_CASE("pci device: what it has is there, and what it has not is nothing") {
  static sim space;
  space.clear();
  const auto slot = space.add(none, 1, 0, 0x1b36, 0x000c, 0x060400, 1);
  space.set32(slot, pci::reg::primary_bus, 0xaa'09'07'03);
  const auto disk = space.add(none, 2, 0, 0x1b36, 0x0010, 0x010802);
  space.msix(disk, 65, 4, 0x2000, 5, 0x3000);
  const auto card = space.add(none, 3, 0, 0x8086, 0x10d3, 0x020000);
  space.msi(card, true, false, 3);

  const pci::device<sim> bridge(space, {0, 1, 0}), first(space, {0, 2, 0}),
      second(space, {0, 3, 0});
  CHECK(bridge.is(kind::pci_bridge));
  const auto buses = bridge.bridge();
  REQUIRE(buses.has_value());
  CHECK_EQ(buses->primary, 3);
  CHECK_EQ(buses->secondary, 7);
  CHECK_EQ(buses->subordinate, 9);
  CHECK(!bridge.msix());
  CHECK(!bridge.msi());

  CHECK(first.is(kind::nvme));
  CHECK(!first.bridge());
  REQUIRE(first.msix().has_value());
  CHECK_EQ(first.msix()->table_size, 65);
  CHECK_EQ(first.msix()->table_bar, 4);
  CHECK(!first.msi());

  REQUIRE(second.msi().has_value());
  CHECK_EQ(second.msi()->max_log2, 3);
  CHECK(second.msi()->is64);
  CHECK(!second.msix());
}

TEST_CASE("pci host: a kind finds its devices") {
  static sim space;
  space.clear();
  space.add(none, 0, 0, 0x1b36, 0x0008, 0x060000);
  space.add(none, 2, 0, 0x8086, 0x10d3, 0x020000);
  space.add(none, 3, 0, 0x1b36, 0x0010, 0x010802);
  const auto no_map = [](phys_addr, std::uint64_t) -> volatile void* { return nullptr; };
  struct no_dma {};
  pci::host pc(space.access(), pci::host_bridge::identity(), no_map, no_dma{});
  CHECK(pc.first(kind::nvme) == pci::address{0, 3, 0});
  CHECK(!pc.first(kind::xhci));
  unsigned count = 0;
  for (const pci::address place : pc.all(kind::any)) {
    CHECK_EQ(place.device, count == 0 ? 0 : count + 1);
    ++count;
  }
  CHECK_EQ(count, 3u);
}

TEST_CASE("pci scan: from the first bus that the caller names") {
  static sim space;
  space.clear();
  space.root_bus = 0x40;
  const auto slot = space.add(none, 1, 0, 0x1b36, 0x000c, 0x060400, 1);
  space.set32(slot, pci::reg::primary_bus, 0x00'41'41'40);
  space.add(slot, 0, 0, 0x1b36, 0x0010, 0x010802);
  unsigned from_0 = 0, from_40 = 0, disks = 0;
  pci::enumerate(space, [&](pci::device<sim>&) { ++from_0; });
  pci::enumerate(space, 0x40, [&](pci::device<sim>& found) {
    ++from_40;
    disks += found.is(kind::nvme) && found.addr() == pci::address{0x41, 0, 0};
  });
  CHECK_EQ(from_0, 0u);
  CHECK_EQ(from_40, 2u);
  CHECK_EQ(disks, 1u);
}

TEST_CASE("pci topology: on the caller's memory, as large as that is") {
  static sim space;
  for (const std::size_t places : {std::size_t{0}, std::size_t{1}, std::size_t{2}}) {
    space.clear();
    space.add(none, 1, 0, 0x1234, 1, 0x020000);
    space.add(none, 2, 0, 0x1234, 2, 0x020000);
    std::array<pci::node, 2> room;
    pci::topology_view found(std::span<pci::node>(room).first(places));
    CHECK_EQ(found.capacity(), places);
    const auto result = pci::assign(space, pci::resources{}, found);
    CHECK_EQ(found.size(), places);
    CHECK_EQ(result.dropped, 2 - places);
    CHECK_EQ(result.complete(), places == 2);
    if (places == 2)
      CHECK(room[1].addr == pci::address{0, 2, 0});
  }
}

TEST_CASE("pci simulated space: a reset goes back to the registers before the first write") {
  static sim space;
  const auto reset = [&](std::size_t port) {
    pci::device bridge(space, {0, space.at(port).device, 0});
    return pci::reset_secondary_bus(
        bridge, [] { return space.now; }, [](std::uint64_t us) { space.now += us; });
  };
  space.clear();
  const auto port = space.add(none, 1, 0, 0x1b36, 0x000c, 0x060400, 1);
  space.pcie(port, pci::port_type::root_port);
  const auto card = space.add(port, 0, 0, 0x8086, 0x10d3, 0x020000);
  space.bar(card, 0, 0x1000, pci::testing::bar_kind::mem32);
  pci::device(space, {0, 1, 0}).write32(pci::reg::primary_bus, 0x0001'0100);
  pci::device(space, {1, 0, 0}).write32(pci::reg::bar0, 0x1000'0000);
  CHECK(reset(port) == pci::reset_state::done);
  CHECK_EQ(space.get32(card, 0), 0x10d3'8086u);
  CHECK_EQ(space.get32(card, pci::reg::bar0), 0u);

  // One that is plugged in later has its own, and what the program wrote into the others is not
  // taken for theirs.
  const auto late_port = space.add(none, 2, 0, 0x1b36, 0x000c, 0x060400, 1);
  space.pcie(late_port, pci::port_type::root_port);
  const auto late = space.add(late_port, 0, 0, 0x8086, 0x1000, 0x020000);
  pci::device(space, {1, 0, 0}).write32(pci::reg::bar0, 0x1000'0000);
  pci::device(space, {0, 2, 0}).write32(pci::reg::primary_bus, 0x0002'0200);
  pci::device(space, {1, 0, 0}).write32(pci::reg::bar0, 0x2000'0000);
  CHECK(reset(port) == pci::reset_state::done);
  CHECK_EQ(space.get32(card, pci::reg::bar0), 0u);
  CHECK(reset(late_port) == pci::reset_state::done);
  CHECK_EQ(space.get32(late, 0), 0x1000'8086u);

  // Where firmware has set something up, snapshot() says what was there before it.
  space.clear();
  const auto slot = space.add(none, 1, 0, 0x1b36, 0x000c, 0x060400, 1);
  space.pcie(slot, pci::port_type::root_port);
  const auto set_up = space.add(slot, 0, 0, 0x8086, 0x10d3, 0x020000);
  space.snapshot();
  space.set32(slot, pci::reg::primary_bus, 0x0001'0100);
  space.set32(set_up, pci::reg::bar0, 0x1000'0000);
  CHECK(reset(slot) == pci::reset_state::done);
  CHECK_EQ(space.get32(set_up, pci::reg::bar0), 0u);
}
