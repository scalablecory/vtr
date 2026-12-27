// pci::host over a simulated configuration space: which functions it finds against what
// `enumerate` finds, a function's registers opened or refused, its interrupts by MSI-X and MSI.
// The registers are memory of the test.
#include <vtr/pci/host.hpp>
#include <vtr/pci/testing/sim_config.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

#include <cstring>
#include <vector>

using namespace vtr;
using pci::testing::bar_kind;

namespace {
using sim = pci::testing::sim_config<16>;
constexpr std::size_t none = sim::none;

// The host copies its way to the configuration space: this one leads to the test's.
struct config_ref {
  sim* to;
  std::uint32_t read32(pci::address a, std::uint16_t off) const { return to->read32(a, off); }
  void write32(pci::address a, std::uint16_t off, std::uint32_t v) const { to->write32(a, off, v); }
};

// Memory that stands for registers, from `base` on. Nothing outside it can be mapped.
struct memory_map {
  static constexpr std::uint64_t base = 0xe000'0000, bytes = 0x10000;
  alignas(8) static inline std::uint8_t registers[bytes];
  static inline std::uint64_t mapped = 0; // the size of the last map
  volatile void* operator()(phys_addr at, std::uint64_t size) const noexcept {
    mapped = size;
    if (at.value < base || at.value + size > base + bytes)
      return nullptr;
    return registers + (at.value - base);
  }
};
struct no_dma {
  int number = 0;
};
using machine = pci::host<config_ref, memory_map, no_dma>;

machine machine_on(sim& s) {
  return machine({&s}, pci::host_bridge::identity(), {}, {.number = 7});
}

constexpr auto is_disk = [](const auto& f) { return f.class_code() == 0x01; };
constexpr auto is_any = [](const auto&) { return true; };

// A disk with registers of 16 KiB at the base of the memory, and a vector table in them.
std::size_t add_disk(sim& s, std::size_t bus = none, std::uint8_t at = 1) {
  const auto i = s.add(bus, at, 0, 0x1b36, 0x0010, 0x010802);
  s.bar(i, 0, 0x4000, bar_kind::mem64);
  s.set32(i, pci::reg::bar0, static_cast<std::uint32_t>(memory_map::base) | 4);
  return i;
}
constexpr pci::address disk_at{0, 1, 0};
constexpr pci::register_window window{.least = 0x2000, .most = 0x8000};

struct refusal {
  vtr::errc code{};
  bool as_io_failure = false, as_invalid = false;
  bool operator==(const refusal&) const = default;
};
refusal open_refused(machine& pc, pci::address at, const pci::register_window& wanted) {
  try {
    (void)pc.open(at, wanted);
  } catch (const vtr::io_failure& e) {
    return {e.code(), true, false};
  } catch (const vtr::invalid_argument& e) {
    return {e.code(), false, true};
  }
  return {};
}
constexpr refusal nobody{errc::not_connected, true, false};
constexpr refusal unusable{errc::unsupported, false, true};

std::uint32_t word_at(std::uint32_t offset) {
  std::uint32_t v;
  std::memcpy(&v, memory_map::registers + offset, 4);
  return v;
}
} // namespace

TEST_CASE("pci host: each open_error has words") {
  CHECK_EQ(testing::error_text_fault(pci::open_error::absent, pci::open_error::unreachable), "");
}

TEST_CASE("pci host: it finds what the scan finds, in the order of their numbers") {
  static sim s;
  s.clear();
  s.add(none, 0, 0, 0x8086, 0x29c0, 0x060000);
  const auto near = s.add(none, 2, 0, 0x1b36, 0x000c, 0x060400, 1); // a bridge to bus 1
  const auto far = s.add(none, 3, 0, 0x1b36, 0x000c, 0x060400, 1);  // one to bus 3
  const auto many = s.add(none, 31, 0, 0x8086, 0x2918, 0x060100);
  s.multifunction(many);
  s.add(none, 31, 2, 0x8086, 0x2922, 0x010601); // function 1 is not there
  s.add(none, 31, 7, 0x8086, 0x2930, 0x0c0500);
  s.set32(near, pci::reg::primary_bus, 0x00020100);
  s.set32(far, pci::reg::primary_bus, 0x00030300);
  const auto deep = s.add(near, 0, 0, 0x1b36, 0x000c, 0x060400, 1); // bus 2, behind bus 1
  s.set32(deep, pci::reg::primary_bus, 0x00020201);
  s.add(deep, 0, 0, 0x1b36, 0x0010, 0x010802);
  s.add(deep, 5, 0, 0x1b36, 0x0010, 0x010802);
  s.add(far, 0, 0, 0x1b36, 0x0010, 0x010802);

  std::size_t scanned = 0;
  config_ref config{&s};
  pci::enumerate(config, [&](pci::device<config_ref>&) { ++scanned; });
  machine pc = machine_on(s);
  std::vector<pci::address> all, disks;
  for (const pci::address a : pc.all(is_any))
    all.push_back(a);
  for (const pci::address a : pc.all(is_disk))
    disks.push_back(a);
  CHECK_EQ(scanned, 10u);
  CHECK_EQ(all.size(), scanned);
  REQUIRE(disks.size() == 4);
  CHECK(disks[0] == pci::address{0, 31, 2});
  CHECK(disks[1] == pci::address{2, 0, 0});
  CHECK(disks[2] == pci::address{2, 5, 0});
  CHECK(disks[3] == pci::address{3, 0, 0});
  CHECK(pc.first(is_disk) == disks[0]);
  CHECK(!pc.first([](const auto& f) { return f.class_code() == 0x02; }));
  CHECK_EQ(pc.function(disks[1]).device_id(), 0x0010u);
}

TEST_CASE("pci host: bridges that name one bus, or their own, end the search") {
  static sim s;
  s.clear();
  const auto one = s.add(none, 1, 0, 0x1b36, 0x000c, 0x060400, 1);
  const auto loop = s.add(none, 2, 0, 0x1b36, 0x000c, 0x060400, 1);
  s.set32(one, pci::reg::primary_bus, 0x00ffff00); // the last bus there is
  s.set32(loop, pci::reg::primary_bus, 0x00000000);
  add_disk(s, one, 0);
  machine pc = machine_on(s);
  std::size_t found = 0;
  for (const pci::address a : pc.all(is_any)) {
    (void)a;
    REQUIRE(++found <= 3);
  }
  CHECK_EQ(found, 3u);
  CHECK(pc.first(is_disk) == pci::address{255, 0, 0});
}

TEST_CASE("pci host: an opened function decodes memory, without DMA or interrupts") {
  static sim s;
  s.clear();
  const auto disk = add_disk(s);
  const auto table = s.msix(disk, 4, 0, 0x3000, 0, 0x3800);
  const auto message = s.msi(disk, true, false);
  s.set32(disk, pci::reg::command, s.get32(disk, pci::reg::command) | pci::cmd::bus_master);
  // As firmware left it:
  s.set32(disk, table, s.get32(disk, table) | 0x8000'0000u);
  s.set32(disk, message, s.get32(disk, message) | 0x0001'0000u);
  machine pc = machine_on(s);
  auto drive = pc.open(disk_at, window);
  const std::uint32_t command = s.get32(disk, pci::reg::command);
  CHECK(command & pci::cmd::memory);
  CHECK(command & pci::cmd::intx_disable);
  CHECK(!(command & pci::cmd::bus_master));
  CHECK(!(s.get32(disk, table) & 0x8000'0000u));
  CHECK(!(s.get32(disk, message) & 0x0001'0000u));
  CHECK_EQ(drive.size(), 0x4000u); // the BAR's, since `most` is more
  CHECK_EQ(memory_map::mapped, 0x4000u);
  CHECK_EQ(drive.bus().registers.value, memory_map::base);
  CHECK_EQ(pc.dma().number, 7);

  drive.start_dma();
  CHECK(s.get32(disk, pci::reg::command) & pci::cmd::bus_master);
  drive.stop_dma();
  CHECK(!(s.get32(disk, pci::reg::command) & pci::cmd::bus_master));
  CHECK(s.get32(disk, pci::reg::command) & pci::cmd::memory);
}

TEST_CASE("pci host: a register past the mapped ones reads all ones, and a write is dropped") {
  static sim s;
  s.clear();
  add_disk(s);
  machine pc = machine_on(s);
  std::memset(memory_map::registers, 0, sizeof memory_map::registers);
  const auto drive = pc.open(disk_at, {.least = 0x2000, .most = 0x2000});
  CHECK_EQ(drive.size(), 0x2000u);
  drive.write<std::uint32_t>(0x1ffc, 0x12345678);
  CHECK_EQ(drive.read<std::uint32_t>(0x1ffc), 0x12345678u);
  drive.write<std::uint32_t>(0x2000, 1);
  CHECK_EQ(word_at(0x2000), 0u);
  CHECK_EQ(drive.read<std::uint32_t>(0x2000), ~0u);
  CHECK_EQ(drive.read<std::uint64_t>(0x1ffc), ~std::uint64_t{0});
  CHECK_EQ(drive.read<std::uint32_t>(0xfffffffc), ~0u);
  CHECK_EQ(pc.open(disk_at, {}).size(), 0x4000u); // all of the BAR, where no limit is given

  machine::opened_type never;
  never.start_dma();
  never.stop_dma();
  never.write<std::uint32_t>(0, 1);
  CHECK_EQ(never.read<std::uint8_t>(0), 0xffu);
}

TEST_CASE("pci host: open says who is not there, and whose registers cannot be had") {
  static sim s;
  s.clear();
  const auto disk = add_disk(s);
  machine pc = machine_on(s);
  CHECK(open_refused(pc, {0, 2, 0}, window) == nobody);
  CHECK(open_refused(pc, disk_at, window) == refusal{});
  CHECK(open_refused(pc, disk_at, {.least = 0x4000, .most = 0x4000}) == refusal{});
  CHECK(open_refused(pc, disk_at, {.least = 0x4001, .most = 0x8000}) == unusable);
  CHECK(open_refused(pc, disk_at, {.bar = 2, .least = 16, .most = 16}) == unusable);

  s.set32(disk, pci::reg::bar0, static_cast<std::uint32_t>(memory_map::base - 0x4000) | 4);
  CHECK(open_refused(pc, disk_at, window) == unusable); // the mapper does not reach it
  s.set32(disk, pci::reg::bar0, 4);
  CHECK(open_refused(pc, disk_at, window) == unusable); // it has no address
  s.fail(disk);
  CHECK(open_refused(pc, disk_at, window) == nobody);

  s.clear();
  const auto ports = s.add(none, 1, 0, 0x1b36, 0x0010, 0x010802);
  s.bar(ports, 0, 0x4000, bar_kind::io);
  s.set32(ports, pci::reg::bar0, 0xc001);
  CHECK(open_refused(pc, disk_at, window) == unusable);
}

TEST_CASE("pci host: a device that lost its address gets the one that it had") {
  static sim s;
  s.clear();
  const auto disk = add_disk(s);
  machine pc = machine_on(s);
  auto again = window;
  again.before = pc.open(disk_at, window).bus();
  CHECK_EQ(again.before.table.value, 0u);
  s.set32(disk, pci::reg::bar0, 4); // pulled out, and back
  CHECK_EQ(pc.open(disk_at, again).bus().registers.value, memory_map::base);
  CHECK_EQ(s.get32(disk, pci::reg::bar0), static_cast<std::uint32_t>(memory_map::base) | 4);
  again.before.registers = bus_addr{memory_map::base + 0x4000}; // one that has one keeps it
  CHECK_EQ(pc.open(disk_at, again).bus().registers.value, memory_map::base);
  // Both halves of it, which here is above what the program can map.
  s.set32(disk, pci::reg::bar0, 4);
  again.before.registers = bus_addr{0x12'e000'0000};
  CHECK(open_refused(pc, disk_at, again) == refusal{errc::unsupported, false, true});
  CHECK_EQ(s.get32(disk, pci::reg::bar0), 0xe000'0004u);
  CHECK_EQ(s.get32(disk, pci::reg::bar0 + 4), 0x12u);
}

TEST_CASE("pci host: a vector table in a BAR of its own gets its address back too") {
  static sim s;
  s.clear();
  const auto disk = add_disk(s);
  s.bar(disk, 3, 0x1000, bar_kind::mem32);
  s.msix(disk, 4, 3, 0, 3, 0x800);
  s.set32(disk, pci::reg::bar0 + 12, static_cast<std::uint32_t>(memory_map::base) + 0x8000);
  machine pc = machine_on(s);
  auto again = window;
  again.before = pc.open(disk_at, window).bus();
  CHECK_EQ(again.before.table.value, memory_map::base + 0x8000);
  s.set32(disk, pci::reg::bar0, 4); // pulled out, and back
  s.set32(disk, pci::reg::bar0 + 12, 0);
  (void)pc.open(disk_at, again);
  CHECK(pc.send_interrupts(disk_at, dma_addr{0xfee0'0000}, 0x41) == pci::interrupt_kind::msix);
  CHECK_EQ(word_at(0x8000), 0xfee00000u);
}

TEST_CASE("pci host: interrupts go by MSI-X, and only the vector's own entry is written") {
  static sim s;
  s.clear();
  const auto disk = add_disk(s);
  const auto table = s.msix(disk, 4, 0, 0x3000, 0, 0x3800);
  const auto message = s.msi(disk, true, false);
  machine pc = machine_on(s);
  (void)pc.open(disk_at, window);
  std::memset(memory_map::registers, 0xee, sizeof memory_map::registers);
  const dma_addr where{0x1'fee0'0000};
  CHECK(pc.send_interrupts(disk_at, where, 0x41, 1) == pci::interrupt_kind::msix);
  CHECK_EQ(word_at(0x300c), 0xeeeeeeeeu);
  CHECK_EQ(word_at(0x3010), 0xfee00000u);
  CHECK_EQ(word_at(0x3014), 1u);
  CHECK_EQ(word_at(0x3018), 0x41u);
  CHECK_EQ(word_at(0x301c), 0u);
  CHECK_EQ(word_at(0x3020), 0xeeeeeeeeu);
  CHECK((s.get32(disk, table) >> 30) == 2u); // enabled, and not masked
  CHECK(!(s.get32(disk, message) & 0x0001'0000u));
  CHECK(s.get32(disk, pci::reg::command) & pci::cmd::memory); // the look at the BAR is over
  CHECK(pc.send_interrupts(disk_at, where, 0x41, 4) == pci::interrupt_kind::none); // four entries
}

TEST_CASE("pci host: a driver of several BARs gets the bridge and the mapping that it was given") {
  static sim s;
  s.clear();
  pci::host_bridge shifted;
  REQUIRE(
      shifted.add({.from = bus_addr{0x1000}, .to = phys_addr{memory_map::base}, .size = 0x100}));
  machine pc({&s}, shifted, {}, {.number = 7});
  const auto at = pc.bridge().to_phys(bus_addr{0x1010}, 4);
  REQUIRE(at.has_value());
  CHECK_EQ(at->value, memory_map::base + 0x10);
  CHECK(pc.mapper()(*at, 4) == memory_map::registers + 0x10);
}

TEST_CASE("pci host: interrupts go by MSI where MSI-X is missing or its table out of reach") {
  static sim s;
  s.clear();
  auto disk = add_disk(s);
  auto message = s.msi(disk, true, false);
  machine pc = machine_on(s);
  (void)pc.open(disk_at, window);
  CHECK(pc.send_interrupts(disk_at, dma_addr{0xfee00000}, 0x41, 1) == pci::interrupt_kind::none);
  CHECK(!(s.get32(disk, message) & 0x0001'0000u));
  CHECK(pc.send_interrupts(disk_at, dma_addr{0xfee00000}, 0x41) == pci::interrupt_kind::msi);
  CHECK(s.get32(disk, message) & 0x0001'0000u);
  CHECK_EQ(s.get32(disk, message + 4u), 0xfee00000u);

  s.clear();
  disk = add_disk(s);
  const auto table = s.msix(disk, 4, 0, 0x3fe0, 0, 0x3800); // half of it is past the BAR
  message = s.msi(disk, true, false);
  CHECK(pc.send_interrupts(disk_at, dma_addr{0xfee00000}, 0x41) == pci::interrupt_kind::msi);
  CHECK(!(s.get32(disk, table) & 0x8000'0000u));

  s.clear();
  disk = add_disk(s);
  s.msix(disk, 4, 0, 0x3fe0, 0, 0x3800);
  CHECK(pc.send_interrupts(disk_at, dma_addr{0xfee00000}, 0x41) == pci::interrupt_kind::none);
}
