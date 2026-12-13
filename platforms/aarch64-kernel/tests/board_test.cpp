// The kernel-image platform's board description, read on the host from the QEMU
// machines' trees (the devicetree fuzz seeds: the raspi3b, raspi4b and zcu102 trees
// compiled from platforms/aarch64-kernel/dts, and QEMU's own virt tree).
#include "fdt_builder.hpp"
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/pci/topology.hpp>
#include <vtr/platform/board.hpp>
#include <vtr/testing/testing.hpp>

namespace dt = vtr::devicetree;
namespace board = vtr::platform::board;

namespace {
std::vector<std::byte> seed(const char* name) {
  std::ifstream in(std::string(VTR_DEVICETREE_CORPUS) + "/" + name, std::ios::binary);
  const std::vector<char> raw((std::istreambuf_iterator<char>(in)),
                              std::istreambuf_iterator<char>());
  std::vector<std::byte> bytes(raw.size());
  std::memcpy(bytes.data(), raw.data(), raw.size());
  return bytes;
}
} // namespace

TEST_CASE("aarch64-kernel board: raspi3b: BCM2836 interrupts, PL011, the BCM2835 blocks") {
  const auto bytes = seed("qemu_raspi3b");
  const auto t = dt::blob::parse(bytes);
  REQUIRE(t.has_value());
  const auto d = board::describe(*t);
  CHECK(d.problem == nullptr);
  CHECK(d.compatible == "raspberrypi,3-model-b");
  CHECK_EQ(d.memory_count, 1u);
  CHECK_EQ(d.memory[0].size, 0x3c000000u);
  CHECK_EQ(d.cpus, 4u);
  CHECK_EQ(d.release[0], 0xd8u);
  CHECK_EQ(d.release[3], 0xf0u);
  CHECK(d.console == board::console_kind::pl011);
  CHECK_EQ(d.console_base, 0x3f201000u);
  CHECK(d.intc == board::intc_kind::bcm2836);
  CHECK_EQ(d.local_intc, 0x40000000u);
  CHECK_EQ(d.armctrl, 0x3f00b200u);
  CHECK(!d.psci);
  CHECK_EQ(d.mailbox, 0x3f00b880u);
  CHECK_EQ(d.mailbox_dma_offset, 0xc0000000u);
  CHECK_EQ(d.rng, 0x3f104000u);
  CHECK_EQ(d.pm, 0x3f100000u);
  CHECK_EQ(d.system_timer, 0x3f003000u);
  CHECK_EQ(d.sdhci, 0x3f300000u);
  CHECK_EQ(d.usb, 0x3f980000u);
}

TEST_CASE("aarch64-kernel board: raspi4b: GIC-400 through the soc ranges, 54 MHz") {
  const auto bytes = seed("qemu_raspi4b");
  const auto t = dt::blob::parse(bytes);
  REQUIRE(t.has_value());
  const auto d = board::describe(*t);
  CHECK(d.problem == nullptr);
  CHECK(d.intc == board::intc_kind::gicv2);
  CHECK_EQ(d.gicd, 0xff841000u);
  CHECK_EQ(d.gicc, 0xff842000u);
  CHECK_EQ(d.timer_ppi, 27u);
  CHECK_EQ(d.console_base, 0xfe201000u);
  CHECK_EQ(d.mailbox, 0xfe00b880u);
  CHECK_EQ(d.rng, 0u); // the BCM2711's RNG200 is another block: not described
}

TEST_CASE("aarch64-kernel board: zcu102: Cadence console with its clock, PSCI by SMC") {
  const auto bytes = seed("qemu_zcu102");
  const auto t = dt::blob::parse(bytes);
  REQUIRE(t.has_value());
  const auto d = board::describe(*t);
  CHECK(d.problem == nullptr);
  CHECK(d.console == board::console_kind::cadence);
  CHECK_EQ(d.console_base, 0xff000000u);
  CHECK_EQ(d.console_clock_hz, 100'000'000u);
  CHECK(d.intc == board::intc_kind::gicv2);
  CHECK_EQ(d.gicd, 0xf9010000u);
  CHECK(d.psci);
  CHECK(!d.psci_hvc);
  CHECK_EQ(d.memory[0].size, 0x80000000u);
  CHECK_EQ(d.gem, 0xff0e0000u);
  CHECK_EQ(d.mailbox, 0u);
}

TEST_CASE("aarch64-kernel board: QEMU's virt tree: GICv2 with v2m, PSCI by HVC") {
  const auto bytes = seed("qemu_virt");
  const auto t = dt::blob::parse(bytes);
  REQUIRE(t.has_value());
  const auto d = board::describe(*t);
  CHECK(d.problem == nullptr);
  CHECK(d.console == board::console_kind::pl011);
  CHECK_EQ(d.console_base, 0x09000000u);
  CHECK(d.intc == board::intc_kind::gicv2);
  CHECK_EQ(d.gicd, 0x08000000u);
  CHECK(d.v2m != 0);
  CHECK(d.psci);
  CHECK_EQ(d.memory[0].base, 0x40000000u);
}

TEST_CASE("aarch64-kernel board: QEMU's virt tree: the PCIe host's ECAM, windows and DMA") {
  const auto bytes = seed("qemu_virt");
  const auto t = dt::blob::parse(bytes);
  REQUIRE(t.has_value());
  const auto h = board::find_pci_host(*t);
  REQUIRE(h.has_value());
  CHECK_EQ(h->ecam, 0x40'1000'0000u); // the high ECAM: 256 buses
  CHECK_EQ(h->ecam_size, 0x1000'0000u);
  CHECK_EQ(h->first_bus, 0u);
  CHECK_EQ(h->last_bus, 255u);
  CHECK_EQ(h->bridge.windows(), 3u);
  CHECK_EQ(h->windows_ignored, 0u);
  CHECK(h->bridge.io_to_phys(vtr::bus_addr{0x1000}, 0x20) == vtr::phys_addr{0x3eff'1000});
  CHECK(h->bridge.to_phys(vtr::bus_addr{0x1000'0000}, 0x1000) == vtr::phys_addr{0x1000'0000});
  const auto r = vtr::pci::resources_of(h->bridge, h->first_bus, h->last_bus);
  CHECK_EQ(r.io.size, 0x1'0000u);
  CHECK_EQ(r.memory.base, 0x1000'0000u);
  CHECK_EQ(r.prefetchable.base, 0x80'0000'0000u);
  CHECK(h->coherent);
  CHECK(!h->iommu);
  CHECK(h->dma_identity);
  // INTx of slot 1, INTA (a root port at 00:01.0) is SPI 4.
  const auto unit = board::pci_unit({0, 1, 0});
  const std::uint32_t pin[1] = {1};
  const auto s = t->map_interrupt(h->node, unit, pin);
  REQUIRE(s.has_value());
  CHECK_EQ(s->cells[1], 4u);
  // A tree without a host bridge has none.
  CHECK(!board::find_pci_host(*dt::blob::parse(seed("qemu_raspi3b"))).has_value());
}

TEST_CASE("aarch64-kernel board: a PCIe host's bus range is clipped to its ECAM window") {
  dt::testing::builder b;
  b.begin("").prop_cells("#address-cells", {2}).prop_cells("#size-cells", {2});
  b.begin("pcie@1")
      .prop_strings("compatible", "pci-host-ecam-generic")
      .prop_cells("reg", {0, 0x3000'0000, 0, 0x0100'0000}) // 16 MiB: 16 buses
      .prop_cells("bus-range", {0, 0xff})
      .prop_cells("#address-cells", {3})
      .prop_cells("#size-cells", {2})
      .prop_cells("iommu-map", {0, 1, 0, 0x10000})
      .end();
  b.end();
  const auto bytes = b.finish();
  const auto t = dt::blob::parse(bytes);
  REQUIRE(t.has_value());
  const auto h = board::find_pci_host(*t);
  REQUIRE(h.has_value());
  CHECK_EQ(h->last_bus, 15u);
  CHECK(h->iommu);    // the platform offers no DMA domain for it
  CHECK(!h->coherent);
}

namespace {
std::vector<std::byte> seeded_tree(const void* seed, std::size_t n, bool with_chosen = true) {
  dt::testing::builder t;
  t.begin("");
  if (with_chosen) {
    t.begin("chosen").prop_strings("stdout-path", "serial0:115200n8");
    if (seed)
      t.prop("rng-seed", seed, n);
    t.end();
  }
  t.end();
  return t.finish();
}
} // namespace

// Decision 0066: the firmware's seed is taken from 32 bytes up; the trees' placeholder,
// a shorter seed, and a tree without one give none (entropy then fails, not weakens).
TEST_CASE("aarch64-kernel board: /chosen/rng-seed from 32 bytes, never the placeholder") {
  std::byte random[64];
  for (std::size_t i = 0; i < sizeof random; ++i)
    random[i] = static_cast<std::byte>(0x5a ^ (i * 37));
  const auto check = [](const std::vector<std::byte>& bytes, std::size_t want) {
    const auto t = dt::blob::parse(bytes);
    REQUIRE(t.has_value());
    CHECK_EQ(board::rng_seed(*t).size(), want);
  };
  check(seeded_tree(random, 64), 64);
  check(seeded_tree(random, 32), 32);
  check(seeded_tree(random, 31), 0);
  check(seeded_tree(nullptr, 0), 0);
  check(seeded_tree(nullptr, 0, false), 0);
  const char placeholder[] = "vtr:rng-seed placeholder: QEMU or a bootloader writes the seed.";
  static_assert(sizeof placeholder == 64);
  check(seeded_tree(placeholder, sizeof placeholder), 0);
  // One byte repeated (P13BG-11): a firmware that zeroed the property or never filled it.
  std::byte same[48];
  for (std::byte fill : {std::byte{0}, std::byte{0xff}, std::byte{0x5a}}) {
    for (auto& b : same)
      b = fill;
    check(seeded_tree(same, sizeof same), 0);
  }
  same[47] = std::byte{1}; // one byte differs: taken (the check is not a quality test)
  check(seeded_tree(same, sizeof same), 48);
  // The seed's bytes are the property's own (the platform wipes them after use).
  const auto bytes = seeded_tree(random, 40);
  const auto t = dt::blob::parse(bytes);
  REQUIRE(t.has_value());
  const auto s = board::rng_seed(*t);
  REQUIRE(s.size() == 40);
  CHECK(std::memcmp(s.data(), random, 40) == 0);
  CHECK(s.data() >= bytes.data() && s.data() + s.size() <= bytes.data() + bytes.size());
}

// P13BG-11: the seed taken is zeroed in the tree, and a zeroed seed is no seed.
TEST_CASE("aarch64-kernel board: wipe_seed zeroes the seed in the tree; it is not taken again") {
  std::byte random[40];
  for (std::size_t i = 0; i < sizeof random; ++i)
    random[i] = static_cast<std::byte>(0x3c ^ (i * 11));
  auto bytes = seeded_tree(random, sizeof random);
  const auto before = bytes;
  const auto t = dt::blob::parse(bytes);
  REQUIRE(t.has_value());
  const auto s = board::rng_seed(*t);
  REQUIRE(s.size() == sizeof random);
  const auto at = static_cast<std::size_t>(s.data() - bytes.data());
  board::wipe_seed(s);
  for (std::size_t i = 0; i < bytes.size(); ++i) {
    const bool in_seed = i >= at && i < at + sizeof random;
    CHECK(bytes[i] == (in_seed ? std::byte{0} : before[i])); // the seed alone
  }
  CHECK(board::rng_seed(*t).empty());
}

// P13BG-3: a ZynqMP tree lists every GEM, the unused ones disabled.
namespace {
std::vector<std::byte> gem_tree(bool gem0_disabled, bool with_handle, std::uint32_t phy_reg) {
  dt::testing::builder t;
  t.begin("")
      .prop_cells("#address-cells", {2})
      .prop_cells("#size-cells", {2})
      .prop_cells("interrupt-parent", {3});
  t.begin("interrupt-controller@f9010000")
      .prop_strings("compatible", "arm,gic-400")
      .prop_cells("#interrupt-cells", {3})
      .prop("interrupt-controller", "", 0)
      .prop_cells("phandle", {3})
      .end();
  t.begin("clock-lsbus")
      .prop_strings("compatible", "fixed-clock")
      .prop_cells("#clock-cells", {0})
      .prop_cells("clock-frequency", {100'000'000})
      .prop_cells("phandle", {1})
      .end();
  t.begin("clock-ahb") // hclk, another rate: the pclk is taken by name
      .prop_strings("compatible", "fixed-clock")
      .prop_cells("#clock-cells", {0})
      .prop_cells("clock-frequency", {250'000'000})
      .prop_cells("phandle", {4})
      .end();
  t.begin("ethernet@ff0b0000")
      .prop_strings("compatible", std::string_view("cdns,zynqmp-gem\0cdns,gem", 24))
      .prop_cells("reg", {0, 0xff0b0000, 0, 0x1000})
      .prop_cells("interrupts", {0, 57, 4});
  if (gem0_disabled)
    t.prop_strings("status", "disabled");
  t.end();
  t.begin("ethernet@ff0e0000")
      .prop_strings("compatible", std::string_view("cdns,zynqmp-gem\0cdns,gem", 24))
      .prop_cells("reg", {0, 0xff0e0000, 0, 0x1000})
      .prop_cells("interrupts", {0, 63, 4})
      .prop_cells("clocks", {4, 1})
      .prop_strings("clock-names", std::string_view("hclk\0pclk", 9))
      .prop_strings("status", "okay");
  if (with_handle)
    t.prop_cells("phy-handle", {2});
  t.begin("mdio").prop_cells("#address-cells", {1}).prop_cells("#size-cells", {0});
  t.begin("ethernet-phy@c").prop_cells("reg", {phy_reg}).prop_cells("phandle", {2}).end();
  t.end().end().end();
  return t.finish();
}
} // namespace

TEST_CASE("aarch64-kernel board: find_gem skips disabled GEMs and takes the PHY handle and pclk") {
  const auto bytes = gem_tree(true, true, 12);
  const auto t = dt::blob::parse(bytes);
  REQUIRE(t.has_value());
  const auto g = board::find_gem(*t);
  REQUIRE(g.has_value());
  CHECK_EQ(g->base, 0xff0e0000u);
  REQUIRE(g->irq.has_value());
  CHECK_EQ(g->irq->cells[1], 63u);
  CHECK_EQ(g->phy, 12);
  CHECK_EQ(g->pclk_hz, 100'000'000u);
  CHECK_EQ(board::describe(*t).gem, 0xff0e0000u); // the description agrees
  // Without status anywhere, the first; without a phy-handle, the port is scanned (-1);
  // a phy-handle naming an address past 31 is a broken tree (-2).
  const auto all = gem_tree(false, false, 12);
  const auto u = dt::blob::parse(all);
  REQUIRE(u.has_value());
  CHECK_EQ(board::find_gem(*u)->base, 0xff0b0000u);
  CHECK_EQ(board::find_gem(*u)->phy, -1);
  CHECK_EQ(board::find_gem(*u)->pclk_hz, 0u);
  const auto bad = gem_tree(true, true, 40);
  const auto b = dt::blob::parse(bad);
  REQUIRE(b.has_value());
  CHECK_EQ(board::find_gem(*b)->phy, -2);
}

TEST_CASE("aarch64-kernel board: a tree without an interrupt controller is a problem") {
  // The mini UART chosen through an alias, a GICv3 refused by name.
  const auto bytes = seed("qemu_raspi3b");
  auto t = dt::blob::parse(bytes);
  REQUIRE(t.has_value());
  CHECK(board::describe(*t).problem == nullptr);
  const auto empty = seed("empty_root");
  const auto e = dt::blob::parse(empty);
  REQUIRE(e.has_value());
  const auto d = board::describe(*e);
  CHECK(d.problem != nullptr);
  CHECK(d.console == board::console_kind::none);
  CHECK_EQ(d.memory_count, 0u);
}

namespace {
// A board with 1 GiB at 0, a /memreserve/ entry, /reserved-memory with a placed region
// and a size-only one, four spin-table cores (one listed twice, one naming the image,
// one naming the reservation), a GIC so the tree is not a problem.
std::vector<std::byte> reserving_tree() {
  dt::testing::builder t;
  t.reserve(0x3b400000, 0x00c00000); // the firmware's carve-out (a framebuffer, say)
  t.begin("").prop_cells("#address-cells", {1}).prop_cells("#size-cells", {1});
  t.begin("memory@0")
      .prop_strings("device_type", "memory")
      .prop_cells("reg", {0, 0x40000000})
      .end();
  t.begin("reserved-memory")
      .prop_cells("#address-cells", {1})
      .prop_cells("#size-cells", {1})
      .prop("ranges", nullptr, 0);
  t.begin("tee@8000000")
      .prop_cells("reg", {0x08000000, 0x01000000})
      .prop("no-map", nullptr, 0)
      .end();
  t.begin("cma").prop_cells("size", {0x04000000}).end(); // placed by the OS: nothing there yet
  t.end();
  t.begin("cpus").prop_cells("#address-cells", {1}).prop_cells("#size-cells", {0});
  const auto cpu = [&](const char* name, std::uint32_t reg, std::uint32_t release) {
    t.begin(name)
        .prop_strings("device_type", "cpu")
        .prop_cells("reg", {reg})
        .prop_strings("enable-method", "spin-table")
        .prop_cells("cpu-release-addr", {0, release})
        .end();
  };
  cpu("cpu@0", 0, 0xd8);
  cpu("cpu@1", 1, 0xe0);
  cpu("cpu@1", 1, 0xe8);       // the same core again
  cpu("cpu@2", 2, 0x80040);    // inside the image (0x80000...)
  cpu("cpu@3", 3, 0x08000010); // inside the reserved TEE region: the firmware's
  cpu("cpu@4", 4, 0x200000);   // in memory the provider hands out
  cpu("cpu@5", 5, 0xe0);       // a release address already taken
  t.end();
  t.begin("intc")
      .prop_strings("compatible", "arm,gic-400")
      .prop_cells("reg", {0x40041000, 0x1000, 0x40042000, 0x2000})
      .end();
  t.end();
  return t.finish();
}
} // namespace

// P13B-3: the firmware's reservations are cut out of free memory with the image and the
// tree; decision 0050's statement.
TEST_CASE("aarch64-kernel board: reservations are kept out of free memory") {
  const auto bytes = reserving_tree();
  const auto t = dt::blob::parse(bytes);
  REQUIRE(t.has_value());
  const auto d = board::describe(*t);
  CHECK(d.problem == nullptr);
  REQUIRE(d.reserved_count == 2u); // the size-only region has no place
  CHECK_EQ(d.reserved[0].base, 0x3b400000u);
  CHECK_EQ(d.reserved[1].base, 0x08000000u);
  CHECK_EQ(d.reserved[1].size, 0x01000000u);
  const board::range image{0x80000, 0x100000}, tree{0x2000000, 0x1800};
  std::vector<board::range> free;
  board::each_free(d, image, tree, board::low_reserve, std::uint64_t{1} << 39,
                   [&](std::uint64_t b, std::uint64_t s) { free.push_back({b, s}); });
  const std::vector<std::pair<std::uint64_t, std::uint64_t>> want = {
      {0x10000, 0x70000},                  // low reserve to the image
      {0x180000, 0x2000000 - 0x180000},    // the image to the tree
      {0x2002000, 0x08000000 - 0x2002000}, // the tree (rounded to pages) to the TEE
      {0x09000000, 0x3b400000 - 0x09000000},
      {0x3c000000, 0x04000000}};
  REQUIRE(free.size() == want.size());
  for (std::size_t i = 0; i < want.size(); ++i) {
    CHECK_EQ(free[i].base, want[i].first);
    CHECK_EQ(free[i].size, want[i].second);
  }
  // Too many reservations stop the boot rather than drop one.
  dt::testing::builder many;
  for (unsigned i = 0; i <= board::max_reserved; ++i)
    many.reserve(0x100000 * (i + 1), 0x1000);
  many.begin("").end();
  const auto mb = many.finish();
  const char* problem = board::describe(*dt::blob::parse(mb)).problem;
  REQUIRE(problem != nullptr);
  CHECK(std::string_view(problem).find("reservations") != std::string_view::npos);
}

// P13B-11: spin-table release addresses outside memory the platform owns, each core
// once.
TEST_CASE("aarch64-kernel board: spin-table cores: release addresses checked, duplicates skipped") {
  const auto bytes = reserving_tree();
  const auto t = dt::blob::parse(bytes);
  REQUIRE(t.has_value());
  const auto d = board::describe(*t);
  const board::range image{0x80000, 0x100000}, tree{0x2000000, 0x1800};
  board::startable out[8];
  const unsigned n = board::startable_cores(*t, d, 0, image, tree, out);
  REQUIRE(n == 3u);
  CHECK_EQ(out[0].mpidr, 0u); // the boot core, not released
  CHECK_EQ(out[0].release, 0u);
  CHECK_EQ(out[1].mpidr, 1u);
  CHECK_EQ(out[1].release, 0xe0u);
  CHECK_EQ(out[2].mpidr, 3u); // inside a reservation: the firmware's memory
  CHECK_EQ(out[2].release, 0x08000010u);
  CHECK(!board::release_allowed(d, 0xd9, image, tree, board::low_reserve)); // misaligned
  CHECK(!board::release_allowed(d, 0, image, tree, board::low_reserve));
  CHECK(!board::release_allowed(d, 0x2000008, image, tree, board::low_reserve)); // the tree
  // An image the firmware loaded inside a reservation (its own load range reserved).
  CHECK(!board::release_allowed(d, 0x08000010, board::range{0x08000000, 0x100}, tree,
                                board::low_reserve));
  CHECK(!board::release_allowed(d, 0x08000010, image, board::range{0x08000000, 0x100},
                                board::low_reserve)); // the tree, likewise
  CHECK(board::release_allowed(d, 0x80000000, image, tree, board::low_reserve)); // not RAM
  // The QEMU raspi3b tree's addresses (0xd8 to 0xf0) stay startable.
  const auto pi = seed("qemu_raspi3b");
  const auto pt = dt::blob::parse(pi);
  REQUIRE(pt.has_value());
  CHECK_EQ(board::startable_cores(*pt, board::describe(*pt), 0, image, tree, out), 4u);
}
