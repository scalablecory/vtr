// reset_below and its parts: what is behind a port has the registers after a reset that it had
// before, byte for byte in the simulated configuration space, and what cannot come back is
// counted.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vtr/pci/reset.hpp>
#include <vtr/pci/testing/sim_config.hpp>
#include <vtr/pci/topology.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using pci::testing::bar_kind;

namespace {
using sim = pci::testing::sim_config<12>;
constexpr std::size_t none = sim::none;

// A root port with a switch behind it, and behind that a disk and a card of two functions; and
// another root port with a card. Addresses are given out, and drivers have started.
struct machine {
  sim space;
  std::size_t port, upstream, slot1, slot2, disk, card, second, other_port, other;
  std::array<std::array<std::uint8_t, 4096>, 12> before{};

  std::size_t bridge(std::size_t parent, std::uint8_t dev, pci::port_type type) {
    const auto at = space.add(parent, dev, 0, 0x1b36, 0x000c, 0x060400, 1);
    space.bridge_windows(at, 32, 64);
    space.pcie(at, type);
    return at;
  }
  machine() {
    port = bridge(none, 1, pci::port_type::root_port);
    upstream = bridge(port, 0, pci::port_type::upstream_port);
    slot1 = bridge(upstream, 2, pci::port_type::downstream_port);
    slot2 = bridge(upstream, 5, pci::port_type::downstream_port);
    disk = space.add(slot1, 0, 0, 0x1b36, 0x0010, 0x010802);
    space.bar(disk, 0, 0x4000, bar_kind::mem64);
    space.bar(disk, 4, 0x100, bar_kind::io);
    space.pcie(disk, pci::port_type::endpoint);
    space.msix(disk, 8, 0, 0x2000, 0, 0x3000);
    card = space.add(slot2, 0, 0, 0x8086, 0x10d3, 0x020000);
    space.multifunction(card);
    space.bar(card, 0, 0x20000, bar_kind::mem32);
    space.bar(card, 2, 0x10000, bar_kind::mem64_prefetch);
    space.wmask32(card, 0x30, 0xffff'0001); // an expansion ROM
    space.wmask32(card, 0x0c, 0x0000'ffff); // cache line size and latency timer
    space.msi(card, true, true, 2);
    space.pcie(card, pci::port_type::endpoint);
    second = space.add(slot2, 0, 1, 0x8086, 0x10d4, 0x020000);
    space.bar(second, 0, 0x1000, bar_kind::mem32);
    space.msi(second, false, false);
    other_port = bridge(none, 3, pci::port_type::root_port);
    other = space.add(other_port, 0, 0, 0x8086, 0x1000, 0x020000);
    space.bar(other, 0, 0x1000, bar_kind::mem32);

    pci::topology<12> found;
    const pci::resources room{
        {0, 0x10000}, {0x1000'0000, 0x1000'0000}, {0x80'0000'0000, 0x1'0000'0000}, 0, 255};
    REQUIRE(pci::assign(space, room, found).complete());
    start_drivers();
    for (std::size_t i = 0; i < space.size(); ++i)
      before[i] = space.at(i).cfg;
  }

  void start_drivers() {
    for (const std::size_t i : {disk, card, second, other})
      at(i).set_command(pci::cmd::memory | pci::cmd::bus_master);
    auto d = at(disk);
    d.enable_msix(*d.msix(), true);
    REQUIRE(pci::enable_error_reporting(d));
    auto c = at(card);
    REQUIRE(c.enable_msi(*c.msi(), dma_addr{0x12'fee0'0000}, 0x40, 1));
    REQUIRE(c.mask_msi(*c.msi(), 1, true));
    c.write32(0x30, 0x1234'0001);
    c.write32(0x0c, 0x4010);
    c.write32(pci::reg::interrupt_line, 11);
    const auto express = pci::read_pcie(c);
    c.write16(express->cap_offset + pci::pcie_reg::link_control, 0x0040);
    auto s = at(second);
    REQUIRE(s.enable_msi(*s.msi(), dma_addr{0xfee0'1000}, 0x33));
    auto up = at(slot1);
    up.write16(pci::reg::bridge_control, pci::bridge_ctl::serr);
    up.write32(pci::reg::io_base_upper, 0x0001'0001); // I/O above 64 KiB, as firmware may give
  }

  // Function i, by the numbers that its bridges have now.
  pci::device<sim> at(std::size_t i) {
    const std::size_t above = space.at(i).parent;
    const std::uint8_t bus =
        above == none ? 0 : static_cast<std::uint8_t>(space.at(above).cfg[pci::reg::secondary_bus]);
    return {space, {bus, space.at(i).device, space.at(i).function}};
  }
  auto clock() {
    return [this] { return space.now; };
  }
  auto sleep() {
    return [this](std::uint64_t us) { space.now += us; };
  }
  template <std::size_t N = 8>
  pci::reset_report reset(std::size_t bridge) {
    std::array<pci::saved_function, N> storage;
    return pci::reset_below(at(bridge), storage, clock(), sleep());
  }
  // Whether function i has each register that it had before the reset.
  bool same(std::size_t i) { return space.at(i).cfg == before[i]; }
};
} // namespace

TEST_CASE("pci reset: each function behind the port has its registers again") {
  machine pc;
  const auto did = pc.reset(pc.port);
  CHECK(did.state == pci::reset_state::done);
  CHECK(did.complete());
  CHECK_EQ(did.functions, 6u);
  CHECK_EQ(did.missing, 0u);
  CHECK_EQ(did.empty_tables, 1u); // the disk's
  CHECK_EQ(did.took_us, pc.space.now);
  CHECK(did.took_us >= 200'000u); // the port's 100 ms, and the switch's
  for (const std::size_t i : {pc.port, pc.upstream, pc.slot1, pc.slot2, pc.disk, pc.card, pc.second,
                              pc.other_port, pc.other})
    CHECK(pc.same(i));
}

TEST_CASE("pci reset: a port inside a switch resets its own slot, and no other") {
  machine pc;
  pc.at(pc.disk).write32(pci::reg::bar0, 0); // would come back if the disk were reset
  const auto did = pc.reset(pc.slot2);
  CHECK(did.complete());
  CHECK_EQ(did.functions, 2u);
  CHECK_EQ(did.empty_tables, 0u);
  CHECK(pc.same(pc.card));
  CHECK(pc.same(pc.second));
  CHECK_EQ(pc.at(pc.disk).read32(pci::reg::bar0) & ~0xfu, 0u);
  CHECK(pc.same(pc.port)); // its retries are visible only while the reset goes on
}

TEST_CASE("pci reset: without enough room, or without a port, nothing is reset") {
  machine pc;
  const unsigned writes = pc.space.writes;
  CHECK(pc.reset<6>(pc.port).state == pci::reset_state::no_room); // the port and six functions
  CHECK(pc.reset<0>(pc.port).state == pci::reset_state::no_room);
  CHECK(pc.reset(pc.disk).state == pci::reset_state::no_port);
  pc.space.fail(pc.port);
  CHECK(pc.reset(pc.port).state == pci::reset_state::no_port);
  pc.space.fail(pc.port, false);
  CHECK_EQ(pc.space.writes, writes);
  CHECK_EQ(pc.space.now, 0u);
  CHECK(!pci::reset_report{}.complete());
  CHECK(pc.reset<7>(pc.port).complete()); // just enough
}

TEST_CASE("pci reset: a slow function gets its registers, one that never answers is counted") {
  machine pc;
  pc.space.at(pc.card).ready_after_reset = 900'000;
  CHECK(pc.reset(pc.port).complete());
  CHECK(pc.same(pc.card));

  pc.space.at(pc.card).ready_after_reset = 60'000'000;
  const auto did = pc.reset(pc.port);
  CHECK(did.state == pci::reset_state::done); // the switch
  CHECK_EQ(did.missing, 1u);
  CHECK(!did.complete());
  CHECK(did.took_us < 1'500'000u);
  CHECK(pc.same(pc.disk));
  CHECK(pc.same(pc.second));
}

TEST_CASE("pci reset: when the device behind the port does not come back, all are missing") {
  machine pc;
  pc.space.at(pc.disk).ready_after_reset = 60'000'000;
  const auto silent = pc.reset(pc.slot1);
  CHECK(silent.state == pci::reset_state::timed_out);
  CHECK_EQ(silent.functions, 1u);
  CHECK_EQ(silent.missing, 1u);
  machine other;
  other.space.at(other.slot2).link_after_reset = 60'000'000;
  const auto down = other.reset(other.slot2);
  CHECK(down.state == pci::reset_state::link_down);
  CHECK_EQ(down.missing, 2u);
}

TEST_CASE("pci reset: another device in the place gets nothing of the old one's") {
  machine pc;
  pc.space.at(pc.disk).reset[2] = 0x77; // the device id that answers after the reset
  const auto did = pc.reset(pc.slot1);
  CHECK(did.state == pci::reset_state::done);
  CHECK_EQ(did.missing, 1u);
  CHECK_EQ(pc.at(pc.disk).device_id(), 0x77);
  CHECK_EQ(pc.at(pc.disk).read32(pci::reg::bar0) & ~0xfu, 0u);
  CHECK_EQ(pc.at(pc.disk).read16(pci::reg::command), 0);
}

TEST_CASE("pci reset: a device that has fallen silent comes back by what was saved before") {
  machine pc;
  std::array<pci::saved_function, 8> storage;
  pci::saved_functions saved(storage);
  const unsigned writes = pc.space.writes;
  REQUIRE(saved.save(pc.at(pc.slot1)));
  CHECK_EQ(saved.functions(), 1u);
  CHECK_EQ(pc.space.writes, writes); // drivers may be running

  pc.space.fail(pc.disk);
  pci::saved_functions late(std::span<pci::saved_function>(storage).last(2));
  REQUIRE(late.save(pc.at(pc.slot1)));
  CHECK_EQ(late.functions(), 0u); // now it is too late

  pci::subtree_reset reset(pc.space, saved, pc.space.now);
  CHECK_EQ(reset.missing(), 1u);
  pc.space.fail(pc.disk, false); // the reset has woken it
  unsigned calls = 0;
  while (const auto next = reset.poll(pc.space.now)) {
    REQUIRE(++calls < 2000);
    const std::uint64_t start = pc.space.now;
    (void)reset.poll(start); // asked again at once, it goes on waiting
    CHECK_EQ(pc.space.now, start);
    pc.space.now = *next;
  }
  CHECK(reset.state() == pci::reset_state::done);
  CHECK_EQ(reset.missing(), 0u);
  CHECK(pc.same(pc.disk));
}

TEST_CASE("pci reset: a bridge that was held in reset is let go, and its errors are not cleared") {
  machine pc;
  const auto control = pci::reg::bridge_control & ~3u;
  pc.space.set32(pc.slot2, control,
                 pc.space.get32(pc.slot2, control) | std::uint32_t{pci::bridge_ctl::secondary_reset}
                                                         << 16);
  pc.space.set32(pc.slot2, pci::reg::io_base,
                 pc.space.get32(pc.slot2, pci::reg::io_base) | 0xf900'0000u);
  std::array<pci::saved_function, 8> storage;
  pci::saved_functions saved(storage);
  REQUIRE(saved.save(pc.at(pc.port)));
  REQUIRE(saved[3].addr == pc.at(pc.slot2).addr());
  REQUIRE(saved.program(pc.space, 3));
  CHECK_EQ(pc.space.get32(pc.slot2, control) >> 16, 0u);
  CHECK_EQ(pc.space.get32(pc.slot2, pci::reg::io_base) >> 24, 0xf9u);
}

TEST_CASE("pci reset: a refused save keeps nothing of the one before") {
  machine pc;
  std::array<pci::saved_function, 3> storage;
  pci::saved_functions saved(storage);
  REQUIRE(saved.save(pc.at(pc.slot2)));
  CHECK_EQ(saved.size(), 3u);
  CHECK(!saved.save(pc.at(pc.port)));
  CHECK_EQ(saved.size(), 0u);
  CHECK_EQ(saved.functions(), 0u);
  REQUIRE(saved.save(pc.at(pc.slot2)));
  CHECK(!saved.save(pc.at(pc.disk)));
  CHECK_EQ(saved.size(), 0u);
}

TEST_CASE("pci reset: a bus that two bridges name is saved once, one that leads back never") {
  sim space;
  const auto first = space.add(none, 1, 0, 0x1b36, 1, 0x060400, 1);
  space.add(first, 0, 0, 0x1234, 1, 0x020000);
  const auto again = space.add(first, 1, 0, 0x1b36, 2, 0x060400, 1);
  const auto same = space.add(first, 2, 0, 0x1b36, 3, 0x060400, 1);
  space.set32(first, pci::reg::primary_bus, 0x00'09'05'00);
  space.set32(again, pci::reg::primary_bus, 0x00'09'05'05); // its own bus
  space.set32(same, pci::reg::primary_bus, 0x00'02'01'05);  // a lower one
  std::array<pci::saved_function, 12> storage;
  pci::saved_functions saved(storage);
  REQUIRE(saved.save(pci::device(space, {0, 1, 0})));
  CHECK_EQ(saved.functions(), 3u);

  // Two bridges on bus 1 that both lead to bus 2, where a card is.
  struct misnumbered {
    std::uint32_t read32(pci::address at, std::uint16_t offset) const {
      const bool port = at == pci::address{0, 1, 0};
      const bool bridge = at.bus == 1 && at.device < 2 && at.function == 0;
      if (!port && !bridge && at != pci::address{2, 0, 0})
        return ~0u;
      switch (offset) {
      case 0:
        return 0x0001'1b36;
      case 0x0c:
        return port || bridge ? 0x0001'0000 : 0;
      case pci::reg::primary_bus:
        return port ? 0x0002'0100 : bridge ? 0x0002'0201 : 0;
      default:
        return 0;
      }
    }
    void write32(pci::address, std::uint16_t, std::uint32_t) {}
  } wrong;
  REQUIRE(saved.save(pci::device(wrong, {0, 1, 0})));
  CHECK_EQ(saved.functions(), 3u); // the two bridges, and the card once
}

TEST_CASE("pci reset: the port above a function, through every bridge") {
  machine pc;
  const auto above = [&](std::size_t i, std::uint8_t first_bus = 0) -> std::optional<pci::address> {
    const auto port = pci::port_above(pc.at(i), first_bus);
    return port ? std::optional(port->addr()) : std::nullopt;
  };
  CHECK(above(pc.disk) == pc.at(pc.slot1).addr());
  CHECK(above(pc.second) == pc.at(pc.slot2).addr());
  CHECK(above(pc.slot2) == pc.at(pc.upstream).addr());
  CHECK(above(pc.upstream) == pc.at(pc.port).addr());
  CHECK(above(pc.other) == pc.at(pc.other_port).addr());
  CHECK(!above(pc.port));
  CHECK(!pci::port_above(pci::device(pc.space, {200, 0, 0}))); // no bridge leads there
  // A host bridge whose buses begin at 2, inside the switch.
  CHECK(above(pc.disk, 2) == pc.at(pc.slot1).addr());
  CHECK(!above(pc.slot1, 2));
  CHECK(!above(pc.port, 2));
}

TEST_CASE("pci reset: each state has a text of its own") {
  using enum pci::reset_state;
  constexpr std::array states{ready, done, no_device, link_down, timed_out, no_port, no_room};
  for (const auto a : states)
    for (const auto b : states)
      CHECK_EQ(std::string_view(describe(a)) == describe(b), a == b);
  CHECK_EQ(std::string_view(describe(asserting)), describe(ready));
}
