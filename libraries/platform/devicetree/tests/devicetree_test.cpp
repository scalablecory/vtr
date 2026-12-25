#include "fdt_builder.hpp"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/devicetree/devicetree.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

namespace dt = vtr::devicetree;
using dt::testing::builder;

namespace {
std::expected<dt::blob, dt::error> parse(const std::vector<std::byte>& v) {
  return dt::blob::parse(std::span<const std::byte>(v.data(), v.size()));
}
} // namespace

TEST_CASE("devicetree: a virt-like tree: paths, compatibles, reg with the parent's cells") {
  const auto bytes = dt::testing::virt_like();
  const auto b = parse(bytes);
  REQUIRE(b.has_value());
  CHECK(b->root().compatible("linux,dummy-virt"));
  const auto mem = b->find_path("/memory@40000000");
  REQUIRE(mem.has_value());
  const auto r = mem->reg(0);
  REQUIRE(r.has_value());
  CHECK_EQ(r->address, 0x40000000u);
  CHECK_EQ(r->size, 0x10000000u);
  CHECK(!mem->reg(1).has_value());
  // A path component without its unit address finds the node.
  CHECK(b->find_path("/memory").has_value());
  CHECK(!b->find_path("/nothing").has_value());
  CHECK(!b->find_path("relative").has_value());
  // stdout-path, read past a NOP.
  const auto chosen = b->find_path("/chosen");
  REQUIRE(chosen.has_value());
  const auto out = chosen->find("stdout-path");
  REQUIRE(out.has_value());
  CHECK(out->string() == std::string_view("/pl011@9000000"));
  // Compatible lists: the second string matches too.
  int uarts = 0;
  b->each_compatible("arm,primecell", [&](const dt::node& n) {
    ++uarts;
    CHECK(n.name() == std::string_view("pl011@9000000"));
    const auto ir = n.find("interrupts");
    REQUIRE(ir.has_value());
    CHECK_EQ(ir->cells(), 3u);
    CHECK(ir->cell(1) == 1u);
    return true;
  });
  CHECK_EQ(uarts, 1);
  // The GIC's two register ranges, and its child frame (cells from the GIC).
  const auto gic = b->find_path("/intc@8000000");
  REQUIRE(gic.has_value());
  CHECK_EQ(gic->reg(1)->address, 0x08010000u);
  std::uint64_t v2m = 0;
  gic->each_child([&](const dt::node& c) {
    if (c.compatible("arm,gic-v2m-frame"))
      v2m = c.reg(0)->address;
    return true;
  });
  CHECK_EQ(v2m, 0x08020000u);
  CHECK(b->by_phandle(0x8002).has_value());
  CHECK(b->by_phandle(0x8002)->name() == std::string_view("intc@8000000"));
  CHECK(!b->by_phandle(7).has_value());
  // CPUs: #address-cells 1, #size-cells 0.
  unsigned cpus = 0;
  b->find_path("/cpus")->each_child([&](const dt::node& c) {
    CHECK(c.reg(0).has_value());
    CHECK_EQ(c.reg(0)->address, cpus);
    CHECK_EQ(c.reg(0)->size, 0u);
    ++cpus;
    return true;
  });
  CHECK_EQ(cpus, 2u);
  // Stopping early stops the walk.
  unsigned seen = 0;
  b->each_node([&](const dt::node&) { return ++seen < 3; });
  CHECK_EQ(seen, 3u);
}

TEST_CASE("devicetree: absent cell counts default to 2 address and 1 size cells") {
  builder t;
  t.begin("").begin("dev@1000").prop_cells("reg", {0, 0x1000, 0x20}).end().end();
  const auto bytes = t.finish();
  const auto b = parse(bytes);
  REQUIRE(b.has_value());
  const auto d = b->find_path("/dev@1000");
  REQUIRE(d.has_value());
  CHECK_EQ(d->reg(0)->address, 0x1000u);
  CHECK_EQ(d->reg(0)->size, 0x20u);
  // Cells past what a property holds are absent, not read beyond it.
  CHECK(!d->find("reg")->cell(3).has_value());
  CHECK(!d->find("reg")->number(2, 2).has_value());
}

TEST_CASE("devicetree: malformed blobs are refused with their reason") {
  const auto good = dt::testing::virt_like();
  auto with = [&](std::size_t off, std::uint32_t v) {
    auto c = good;
    for (int s = 3; s >= 0; --s, v >>= 8)
      c[off + static_cast<std::size_t>(s)] = static_cast<std::byte>(v & 0xff);
    return c;
  };
  CHECK(parse({}).error() == dt::error::too_short);
  CHECK(parse(with(0, 0xfeedd00d)).error() == dt::error::bad_magic);
  CHECK(parse(with(4, static_cast<std::uint32_t>(good.size() + 1))).error() ==
        dt::error::too_short);
  CHECK(parse(with(20, 15)).error() == dt::error::bad_version);
  CHECK(parse(with(24, 18)).error() == dt::error::bad_version);
  CHECK(parse(with(8, 0xfffffff0)).error() == dt::error::bad_layout);  // structure offset
  CHECK(parse(with(36, 0x7ffffff0)).error() == dt::error::bad_layout); // structure size
  CHECK(parse(with(12, static_cast<std::uint32_t>(good.size()))).error() ==
        dt::error::bad_layout); // strings past the end (size > 0)
  {
    std::vector<std::byte> trunc(good.begin(), good.begin() + 30);
    CHECK(parse(trunc).error() == dt::error::too_short);
  }
  {
    builder t;
    t.begin("").raw(7).end();
    CHECK(parse(t.finish()).error() == dt::error::bad_token);
  }
  {
    builder t;
    t.begin("").end().end();
    CHECK(parse(t.finish()).error() == dt::error::unbalanced);
  }
  {
    builder t;
    t.begin("").begin("open");
    CHECK(parse(t.finish()).error() == dt::error::unbalanced);
  }
  {
    builder t;
    t.begin("").end().begin("second").end();
    CHECK(parse(t.finish()).error() == dt::error::bad_token);
  }
  {
    builder t;
    t.prop_cells("orphan", {1}).begin("").end();
    CHECK(parse(t.finish()).error() == dt::error::bad_token);
  }
  {
    builder t;
    t.begin("").end();
    CHECK(parse(t.finish(false)).error() == dt::error::bad_token); // no FDT_END: runs off
  }
  {
    builder t;
    t.begin("");
    for (unsigned i = 0; i < dt::max_depth; ++i)
      t.begin("n");
    for (unsigned i = 0; i <= dt::max_depth; ++i)
      t.end();
    CHECK(parse(t.finish()).error() == dt::error::too_deep);
  }
  {
    builder t; // exactly max_depth levels: accepted
    t.begin("");
    for (unsigned i = 1; i < dt::max_depth; ++i)
      t.begin("n");
    for (unsigned i = 0; i < dt::max_depth; ++i)
      t.end();
    CHECK(parse(t.finish()).has_value());
  }
  {
    // A property whose length runs past the block.
    builder t;
    t.begin("").raw(3).raw(0x1000).raw(0).end();
    CHECK(parse(t.finish()).error() == dt::error::bad_token);
  }
  {
    // A property name offset outside the strings block.
    builder t;
    t.begin("").raw(3).raw(0).raw(0x4000).end();
    CHECK(parse(t.finish()).error() == dt::error::bad_name);
  }
  {
    // A property name inside the strings block with no terminator before its end (M3
    // review M3A-7): the strings block is the blob's tail, so its last NUL is the last byte.
    builder t;
    t.begin("").prop_cells("ab", {1}).end();
    auto v = t.finish();
    REQUIRE(parse(v).has_value());
    REQUIRE(v.back() == std::byte{0});
    v.back() = std::byte{'c'};
    CHECK(parse(v).error() == dt::error::bad_name);
  }
  {
    // A node name with no terminator before the end of the block.
    std::vector<std::byte> v = good;
    builder t;
    t.raw(1).raw(0x41414141);
    auto bad = t.finish(false);
    CHECK(parse(bad).error() == dt::error::bad_name);
  }
}

TEST_CASE("devicetree: QEMU's virt machine tree (dumpdtb, QEMU 8.2, 256 MiB, cortex-a76)") {
  // The seed in the fuzz corpus: QEMU's own output, trimmed to its blocks.
  const std::string path = std::string(VTR_DEVICETREE_CORPUS) + "/qemu_virt";
  std::ifstream in(path, std::ios::binary);
  REQUIRE(in.good());
  const std::vector<char> raw((std::istreambuf_iterator<char>(in)),
                              std::istreambuf_iterator<char>());
  std::vector<std::byte> bytes(raw.size());
  std::memcpy(bytes.data(), raw.data(), raw.size());
  const auto b = parse(bytes);
  REQUIRE(b.has_value());
  CHECK(b->root().compatible("linux,dummy-virt"));
  const auto mem = b->find_path("/memory");
  REQUIRE(mem.has_value());
  CHECK_EQ(mem->reg(0)->address, 0x40000000u);
  CHECK_EQ(mem->reg(0)->size, 256u << 20);
  const auto out = b->find_path("/chosen")->find("stdout-path");
  REQUIRE(out.has_value());
  const auto uart = b->find_path(*out->string());
  REQUIRE(uart.has_value());
  CHECK(uart->compatible("arm,pl011"));
  CHECK_EQ(uart->reg(0)->address, 0x09000000u);
  unsigned gics = 0, timers = 0, psci = 0;
  b->each_compatible("arm,cortex-a15-gic", [&](const dt::node& n) {
    ++gics;
    CHECK_EQ(n.reg(0)->address, 0x08000000u);
    CHECK_EQ(n.reg(1)->address, 0x08010000u);
    return true;
  });
  b->each_compatible("arm,armv8-timer", [&](const dt::node& n) {
    ++timers;
    // Four PPIs (secure, non-secure physical, virtual, hypervisor), 3 cells each.
    CHECK_EQ(n.find("interrupts")->cells(), 12u);
    CHECK(n.find("interrupts")->cell(7) == 11u); // the virtual timer: PPI 11 (INTID 27)
    return true;
  });
  b->each_compatible("arm,psci-0.2", [&](const dt::node& n) {
    ++psci;
    CHECK(n.find("method")->string() == std::string_view("hvc"));
    return true;
  });
  CHECK_EQ(gics, 1u);
  CHECK_EQ(timers, 1u);
  CHECK_EQ(psci, 1u);
  unsigned pcie = 0;
  b->each_compatible("pci-host-ecam-generic", [&](const dt::node& n) {
    ++pcie;
    CHECK(n.reg(0).has_value()); // ECAM window
    // QEMU's windows: I/O space at 0x3eff0000, 32-bit memory one to one at 0x10000000,
    // 64-bit memory one to one at 0x80_0000_0000 (hw/arm/virt.c, create_pcie).
    const auto io = n.range(0), mem32 = n.range(1), mem64 = n.range(2);
    REQUIRE(io && mem32 && mem64);
    CHECK_EQ((io->child_hi >> 24) & 3, 1u);
    CHECK_EQ(io->parent, 0x3eff0000u);
    CHECK_EQ((mem32->child_hi >> 24) & 3, 2u);
    CHECK_EQ(mem32->child, 0x10000000u);
    CHECK_EQ(mem32->parent, 0x10000000u);
    CHECK_EQ(mem32->size, 0x2eff0000u);
    CHECK_EQ((mem64->child_hi >> 24) & 3, 3u);
    CHECK_EQ(mem64->child, mem64->parent);
    CHECK(!n.range(3).has_value());
    // INTx through its interrupt-map: slot s pin p is SPI 3 + (s + p - 1) mod 4, level
    // high (hw/arm/virt.c, create_pcie_irq_map), whatever the bus and function.
    const auto spi = [&](std::uint32_t slot, std::uint32_t pin, std::uint32_t fn = 0) {
      const std::uint32_t unit[3] = {slot << 11 | fn << 8, 0, 0}, irq[1] = {pin};
      const auto s = b->map_interrupt(n, unit, irq);
      return s && s->count == 3 && s->provider.compatible("arm,cortex-a15-gic") &&
                     s->cells[0] == 0 && s->cells[2] == 4
                 ? std::optional<std::uint32_t>(s->cells[1])
                 : std::nullopt;
    };
    CHECK(spi(0, 1) == 3u);
    CHECK(spi(1, 1) == 4u);
    CHECK(spi(2, 2) == 6u);
    CHECK(spi(3, 4) == 5u);    // (3 + 3) mod 4 = 2
    CHECK(spi(5, 1, 3) == 4u); // slot 5 is slot 1 under the mask; the function is masked
    // A pin out of range matches no entry; cell counts other than the nexus's are refused.
    CHECK(!spi(0, 5).has_value());
    const std::uint32_t two[2] = {0, 0}, pin[1] = {1};
    CHECK(!b->map_interrupt(n, two, pin).has_value());
    return true;
  });
  CHECK_EQ(pcie, 1u);
}

TEST_CASE("devicetree: ranges entries with their own and their parent's cell counts") {
  builder t;
  t.begin("")
      .prop_cells("#address-cells", {1})
      .prop_cells("#size-cells", {1})
      .begin("bus")
      .prop_cells("#address-cells", {3})
      .prop_cells("#size-cells", {2})
      // phys.hi (32-bit memory), mid, lo | parent (1 cell) | size (2 cells), twice; then a
      // partial entry, which is not one.
      .prop_cells("ranges", {0x02000000, 0, 0x4000'0000, 0xc000'0000, 0, 0x1000'0000, //
                             0x03000000, 1, 0, 0xd000'0000, 1, 0,                     //
                             0x02000000, 0, 0})
      .end()
      .begin("flat")
      .prop_cells("ranges", {}) // empty: an identity, nothing to read
      .end()
      .begin("odd")
      .prop_cells("#address-cells", {4}) // more than a range can hold: refused
      .prop_cells("ranges", {0, 0, 0, 0, 0, 1})
      .end()
      .end();
  const auto bytes = t.finish();
  const auto b = parse(bytes);
  REQUIRE(b.has_value());
  const auto bus = b->find_path("/bus");
  REQUIRE(bus.has_value());
  const auto r0 = bus->range(0), r1 = bus->range(1);
  REQUIRE(r0 && r1);
  CHECK_EQ(r0->child_hi, 0x02000000u);
  CHECK_EQ(r0->child, 0x4000'0000u);
  CHECK_EQ(r0->parent, 0xc000'0000u);
  CHECK_EQ(r0->size, 0x1000'0000u);
  CHECK_EQ(r1->child, 0x1'0000'0000u);
  CHECK_EQ(r1->parent, 0xd000'0000u);
  CHECK_EQ(r1->size, 0x1'0000'0000u);
  CHECK(!bus->range(2).has_value()); // the partial third
  CHECK(!bus->range(~std::size_t{0}).has_value());
  CHECK(!b->find_path("/flat")->range(0).has_value());
  CHECK(!b->find_path("/odd")->range(0).has_value());
  CHECK(!b->root().range(0).has_value()); // no ranges at all
}

// M3 review M3A-2: in a 32-bit size_t a property length from 0xfffffffd up padded to 0, so
// parse accepted it and its value span ran ~4 GiB past the blob. The check is generic over
// the size type, so the 32-bit case runs here.
TEST_CASE("devicetree: a property length near 2^32 does not fit, whatever size_t is") {
  using vtr::devicetree::detail::value_fits;
  for (std::uint32_t len : {0xfffffffcu, 0xfffffffdu, 0xfffffffeu, 0xffffffffu}) {
    CHECK(!value_fits(len, std::uint32_t{64}));
    CHECK(!value_fits(len, std::size_t{64}));
  }
  CHECK(value_fits(5, std::uint32_t{8})); // padded to 8
  CHECK(!value_fits(5, std::uint32_t{7}));
  CHECK(value_fits(0, std::uint32_t{0}));
}

TEST_CASE("devicetree: string properties must be terminated; lists are searched whole") {
  builder t;
  t.begin("").prop("bad", "abc", 3).prop_strings("list", std::string_view("a\0bb\0ccc", 8)).end();
  const auto bytes = t.finish();
  const auto b = parse(bytes);
  REQUIRE(b.has_value());
  CHECK(!b->root().find("bad")->string().has_value());
  CHECK(!b->root().find("bad")->has_string("abc"));
  const auto l = b->root().find("list");
  CHECK(l->has_string("a"));
  CHECK(l->has_string("bb"));
  CHECK(l->has_string("ccc"));
  CHECK(!l->has_string("b"));
  CHECK(!l->has_string("cc"));
}

namespace {
std::vector<std::byte> seed(const char* name) {
  const std::string path = std::string(VTR_DEVICETREE_CORPUS) + "/" + name;
  std::ifstream in(path, std::ios::binary);
  const std::vector<char> raw((std::istreambuf_iterator<char>(in)),
                              std::istreambuf_iterator<char>());
  std::vector<std::byte> bytes(raw.size());
  std::memcpy(bytes.data(), raw.data(), raw.size());
  return bytes;
}
} // namespace

TEST_CASE("devicetree: raspi3b: soc addresses translate through ranges to the ARM's view") {
  const auto bytes = seed("qemu_raspi3b"); // platforms/aarch64-kernel/dts/raspi3b.dts
  const auto b = parse(bytes);
  REQUIRE(b.has_value());
  const auto uart = b->resolve("serial0:115200n8");
  REQUIRE(uart.has_value());
  CHECK(uart->compatible("arm,pl011"));
  CHECK_EQ(uart->reg(0)->address, 0x7e201000u); // the VideoCore bus address
  const auto cpu = b->cpu_reg(*uart, 0);
  REQUIRE(cpu.has_value());
  CHECK_EQ(cpu->address, 0x3f201000u);
  CHECK_EQ(cpu->size, 0x200u);
  // The second range: the local controller is identity mapped.
  const auto local = b->find_path("/soc/local_intc");
  REQUIRE(local.has_value());
  CHECK_EQ(b->cpu_reg(*local, 0)->address, 0x40000000u);
  // Memory is at the root: nothing to translate.
  CHECK_EQ(b->cpu_reg(*b->find_path("/memory"), 0)->size, 0x3c000000u);
  const auto mini = b->resolve("serial1");
  REQUIRE(mini.has_value());
  CHECK(mini->compatible("brcm,bcm2835-aux-uart"));
  CHECK_EQ(b->cpu_reg(*mini, 0)->address, 0x3f215040u);
  CHECK(b->parent(*mini) == b->find_path("/soc"));
}

TEST_CASE("devicetree: raspi3b: interrupts through interrupt-parent, chained controllers") {
  const auto bytes = seed("qemu_raspi3b");
  const auto b = parse(bytes);
  REQUIRE(b.has_value());
  const auto uart = b->resolve("serial0");
  const auto irq = b->interrupt(*uart, 0); // the root's interrupt-parent: armctrl
  REQUIRE(irq.has_value());
  CHECK(irq->provider.compatible("brcm,bcm2836-armctrl-ic"));
  CHECK_EQ(irq->count, 2u);
  CHECK_EQ(irq->cells[0], 2u);
  CHECK_EQ(irq->cells[1], 25u);
  CHECK(!b->interrupt(*uart, 1)); // one entry only
  // armctrl itself raises the local controller's GPU line.
  const auto up = b->interrupt(irq->provider, 0);
  REQUIRE(up.has_value());
  CHECK(up->provider.compatible("brcm,bcm2836-l1-intc"));
  CHECK_EQ(up->cells[0], 8u);
  // The timer's own interrupt-parent overrides the root's: the third entry is virtual.
  std::optional<dt::node> timer;
  b->each_compatible("arm,armv7-timer", [&](const dt::node& n) {
    timer = n;
    return false;
  });
  REQUIRE(timer.has_value());
  const auto virt = b->interrupt(*timer, 2);
  REQUIRE(virt.has_value());
  CHECK(virt->provider.compatible("brcm,bcm2836-l1-intc"));
  CHECK_EQ(virt->cells[0], 3u);
}

TEST_CASE("devicetree: raspi3b: clocks, gates and dma-ranges") {
  const auto bytes = seed("qemu_raspi3b");
  const auto b = parse(bytes);
  REQUIRE(b.has_value());
  const auto uart = b->resolve("serial0");
  CHECK(b->clock_rate(*uart, 0) == 48'000'000u);
  CHECK(b->clock_rate(*uart, 1) == 250'000'000u);
  CHECK(!b->clock_rate(*uart, 2));
  // The mini UART's clock is the AUX gate (one cell), whose rate is the core clock's.
  const auto mini = b->resolve("serial1");
  const auto c = b->clock(*mini, 0);
  REQUIRE(c.has_value());
  CHECK(c->provider.compatible("brcm,bcm2835-aux"));
  CHECK_EQ(c->count, 1u);
  CHECK(b->clock_rate(*mini, 0) == 250'000'000u);
  // The VideoCore reaches the first GiB through its uncached alias.
  const auto mbox = b->find_path("/soc/mailbox");
  REQUIRE(mbox.has_value());
  CHECK(b->dma_address(*mbox, 0x1000) == 0xc0001000u);
  CHECK(!b->dma_address(*mbox, 0x3f000000)); // outside dma-ranges
  // Nothing above /memory has dma-ranges: 1:1.
  CHECK(b->dma_address(*b->find_path("/memory"), 0x1234) == 0x1234u);
}

TEST_CASE("devicetree: raspi4b and zcu102: two-cell roots, empty ranges, three-cell GIC") {
  const auto b4 = seed("qemu_raspi4b");
  const auto p4 = parse(b4);
  REQUIRE(p4.has_value());
  const auto uart = p4->resolve("serial0");
  REQUIRE(uart.has_value());
  CHECK_EQ(p4->cpu_reg(*uart, 0)->address, 0xfe201000u);
  const auto irq = p4->interrupt(*uart, 0);
  REQUIRE(irq.has_value());
  CHECK(irq->provider.compatible("arm,gic-400"));
  CHECK_EQ(irq->count, 3u);
  CHECK_EQ(irq->cells[1], 121u);
  CHECK_EQ(p4->cpu_reg(irq->provider, 0)->address, 0xff841000u);
  CHECK_EQ(p4->cpu_reg(irq->provider, 1)->address, 0xff842000u);
  const auto bz = seed("qemu_zcu102");
  const auto pz = parse(bz);
  REQUIRE(pz.has_value());
  const auto zu = pz->resolve("serial0:115200n8");
  REQUIRE(zu.has_value());
  CHECK(zu->compatible("cdns,uart-r1p12"));
  CHECK_EQ(pz->cpu_reg(*zu, 0)->address, 0xff000000u); // `ranges;`: identity
  CHECK(pz->clock_rate(*zu, 0) == 100'000'000u);
}

TEST_CASE("devicetree: translation refuses what a bus does not map") {
  builder t;
  t.begin("").prop_cells("#address-cells", {1}).prop_cells("#size-cells", {1});
  t.begin("closed").prop_cells("#address-cells", {1}).prop_cells("#size-cells", {1});
  t.begin("dev@10").prop_cells("reg", {0x10, 0x10}).end().end();
  t.begin("bus").prop_cells("#address-cells", {1}).prop_cells("#size-cells", {1});
  t.prop_cells("ranges", {0x1000, 0x80001000, 0x100});
  t.begin("in@1000").prop_cells("reg", {0x1000, 0x100}).end();
  t.begin("straddles@10f0").prop_cells("reg", {0x10f0, 0x20}).end();
  t.begin("outside@2000").prop_cells("reg", {0x2000, 0x10}).end();
  t.end().end();
  const auto bytes = t.finish();
  const auto b = parse(bytes);
  REQUIRE(b.has_value());
  CHECK(!b->cpu_reg(*b->find_path("/closed/dev"), 0)); // no `ranges`
  CHECK(b->cpu_reg(*b->find_path("/bus/in"), 0)->address == 0x80001000u);
  CHECK(!b->cpu_reg(*b->find_path("/bus/straddles"), 0)); // runs past the range
  CHECK(!b->cpu_reg(*b->find_path("/bus/outside"), 0));
  CHECK(!b->cpu_reg(*b->find_path("/bus/in"), 1)); // one reg entry
  // A node of another blob is not in this one.
  const auto copy = bytes; // the same tree in other memory
  const auto other = parse(copy);
  std::array<dt::node, dt::max_depth> l;
  CHECK_EQ(b->lineage(other->root(), l), 0u);
  CHECK_EQ(b->lineage(b->root(), l), 1u);
}

TEST_CASE("devicetree: bad specifiers: no parent, bad cell counts, dangling phandles") {
  builder t;
  t.begin("");
  t.begin("ic").prop_cells("phandle", {1}).prop_cells("#interrupt-cells", {5}).end();
  t.begin("ic2").prop_cells("phandle", {2}).end(); // no #interrupt-cells
  t.begin("clk").prop_cells("phandle", {3}).prop_cells("#clock-cells", {1}).end();
  t.begin("loop").prop_cells("phandle", {4}).prop_cells("clocks", {4}).end();
  t.begin("a").prop_cells("interrupts", {1}).end(); // no parent
  t.begin("b").prop_cells("interrupt-parent", {1}).prop_cells("interrupts", {1}).end();
  t.begin("c").prop_cells("interrupt-parent", {2}).prop_cells("interrupts", {1}).end();
  t.begin("d").prop_cells("interrupt-parent", {9}).prop_cells("interrupts", {1}).end();
  t.begin("e").prop_cells("clocks", {3}).end();    // a cell missing
  t.begin("f").prop_cells("clocks", {9, 0}).end(); // no such provider
  t.begin("aliases").prop_strings("rel", "soc/x").end();
  t.end();
  const auto bytes = t.finish();
  const auto b = parse(bytes);
  REQUIRE(b.has_value());
  for (const char* p : {"/a", "/b", "/c", "/d"})
    CHECK(!b->interrupt(*b->find_path(p), 0));
  CHECK(!b->clock(*b->find_path("/e"), 0));
  CHECK(!b->clock(*b->find_path("/f"), 0));
  CHECK(!b->clock_rate(*b->find_path("/loop"), 0)); // a provider that is its own parent
  CHECK(!b->resolve("rel"));                        // an alias must be absolute
  CHECK(!b->resolve("missing"));
  CHECK(b->resolve("/aliases:opts").has_value());
  // An empty node has no properties and no children.
  const dt::node empty;
  CHECK(!empty.find("reg"));
  unsigned kids = 0;
  empty.each_child([&](const dt::node&) { return ++kids, true; });
  CHECK_EQ(kids, 0u);
}

TEST_CASE("devicetree: interrupt-map: parent unit addresses, no mask, and malformed maps") {
  builder t;
  t.begin("");
  // A parent with no #address-cells (none in the map) and one with two.
  t.begin("ic").prop_cells("phandle", {1}).prop_cells("#interrupt-cells", {2}).end();
  t.begin("gic")
      .prop_cells("phandle", {2})
      .prop_cells("#interrupt-cells", {3})
      .prop_cells("#address-cells", {2})
      .end();
  t.begin("bad").prop_cells("phandle", {3}).prop_cells("#interrupt-cells", {9}).end();
  // No mask: every cell compared. Entries: (unit 1, irq 1) -> ic <7 8>;
  // (unit 2, irq 1) -> gic <0 0> <0 40 4>.
  t.begin("nexus")
      .prop_cells("#address-cells", {1})
      .prop_cells("#interrupt-cells", {1})
      .prop_cells("interrupt-map", {1, 1, 1, 7, 8, 2, 1, 2, 0, 0, 0, 40, 4})
      .end();
  t.begin("truncated") // the last entry's specifier is cut short
      .prop_cells("#address-cells", {1})
      .prop_cells("#interrupt-cells", {1})
      .prop_cells("interrupt-map", {1, 1, 2, 0, 0, 0, 40})
      .end();
  t.begin("dangling") // names a phandle no node has
      .prop_cells("#address-cells", {1})
      .prop_cells("#interrupt-cells", {1})
      .prop_cells("interrupt-map", {1, 1, 9, 7, 8})
      .end();
  t.begin("badparent") // a parent with #interrupt-cells past 4
      .prop_cells("#address-cells", {1})
      .prop_cells("#interrupt-cells", {1})
      .prop_cells("interrupt-map", {1, 1, 3, 7})
      .end();
  t.end();
  const auto bytes = t.finish();
  const auto b = parse(bytes);
  REQUIRE(b.has_value());
  const auto look = [&](const char* path, std::uint32_t unit, std::uint32_t irq) {
    const std::uint32_t u[1] = {unit}, i[1] = {irq};
    return b->map_interrupt(*b->find_path(path), u, i);
  };
  auto s = look("/nexus", 1, 1);
  REQUIRE(s.has_value());
  CHECK(s->provider == *b->find_path("/ic"));
  CHECK_EQ(s->count, 2u);
  CHECK_EQ(s->cells[0], 7u);
  CHECK_EQ(s->cells[1], 8u);
  s = look("/nexus", 2, 1); // past an entry whose parent has no address cells
  REQUIRE(s.has_value());
  CHECK(s->provider == *b->find_path("/gic"));
  CHECK_EQ(s->cells[1], 40u);
  CHECK(!look("/nexus", 3, 1).has_value()); // no mask: the unit must match exactly
  CHECK(!look("/truncated", 1, 1).has_value());
  CHECK(!look("/dangling", 1, 1).has_value());
  CHECK(!look("/badparent", 1, 1).has_value());
  CHECK(!look("/ic", 1, 1).has_value()); // not a nexus
}

// P13B-3: the reservation block is read (and checked), so the platform can keep the
// firmware's memory out of its own.
TEST_CASE("devicetree: the memory reservation block's entries, checked") {
  builder t;
  t.reserve(0x0, 0x1000).reserve(0x3b400000, 0x00c00000);
  t.begin("").end();
  const auto bytes = t.finish();
  const auto b = parse(bytes);
  REQUIRE(b.has_value());
  REQUIRE(b->reservation(0).has_value());
  CHECK_EQ(b->reservation(0)->address, 0u);
  CHECK_EQ(b->reservation(0)->size, 0x1000u);
  REQUIRE(b->reservation(1).has_value());
  CHECK_EQ(b->reservation(1)->address, 0x3b400000u);
  CHECK_EQ(b->reservation(1)->size, 0x00c00000u);
  CHECK(!b->reservation(2));
  // None: the virt-like tree's block holds only its terminator.
  const auto v = dt::testing::virt_like();
  CHECK(!parse(v)->reservation(0));
  auto with = [&](std::uint32_t off) {
    auto c = bytes;
    for (int s = 3; s >= 0; --s, off >>= 8)
      c[16 + static_cast<std::size_t>(s)] = static_cast<std::byte>(off & 0xff);
    return c;
  };
  CHECK(parse(with(44)).error() == dt::error::bad_layout); // not 8-byte aligned
  CHECK(parse(with(32)).error() == dt::error::bad_layout); // inside the header
  CHECK(parse(with(static_cast<std::uint32_t>(bytes.size()))).error() ==
        dt::error::bad_layout); // no terminator inside the blob
  // Misaligned and nothing else wrong: an entry (2^32, 0) puts 16 zero bytes at offset 44,
  // a terminator there if alignment were not checked.
  builder z;
  z.reserve(0x1'0000'0000, 0);
  z.begin("").end();
  auto zb = z.finish();
  REQUIRE(parse(zb).has_value());
  zb[19] = std::byte{44};
  const auto misaligned = parse(zb);
  CHECK(!misaligned.has_value() && misaligned.error() == dt::error::bad_layout);
  // Entries running to the end of the blob without a terminating pair.
  auto open = bytes;
  for (std::size_t i = 40; i < open.size(); ++i)
    open[i] = std::byte{0xff};
  CHECK(!parse(open).has_value());
}

// P13B-13: DMA addresses through every bus level's dma-ranges (the BCM2711's emmc2bus
// inside scb), not only the nearest's.
TEST_CASE("devicetree: dma-ranges on two bus levels compose") {
  builder t;
  t.begin("").prop_cells("#address-cells", {1}).prop_cells("#size-cells", {1});
  t.begin("scb")
      .prop_cells("#address-cells", {1})
      .prop_cells("#size-cells", {1})
      .prop("ranges", nullptr, 0)
      // scb bus 0x10000000 is CPU 0x0, 1 GiB
      .prop_cells("dma-ranges", {0x10000000, 0x00000000, 0x40000000});
  t.begin("emmc2bus")
      .prop_cells("#address-cells", {1})
      .prop_cells("#size-cells", {1})
      .prop("ranges", nullptr, 0)
      // emmc2bus 0xc0000000 is scb 0x10000000, 1 GiB
      .prop_cells("dma-ranges", {0xc0000000, 0x10000000, 0x40000000});
  t.begin("emmc2").prop_cells("reg", {0x7e340000, 0x100}).end();
  t.end().end();
  t.begin("plain").begin("dev").end().end();
  t.end();
  const auto bytes = t.finish();
  const auto b = parse(bytes);
  REQUIRE(b.has_value());
  const auto emmc = b->find_path("/scb/emmc2bus/emmc2");
  REQUIRE(emmc.has_value());
  CHECK(b->dma_address(*emmc, 0x1000) == 0xc0001000u);
  CHECK(!b->dma_address(*emmc, 0x50000000)); // past scb's window
  CHECK(b->dma_address(*b->find_path("/plain/dev"), 0x1234) == 0x1234u);
}

TEST_CASE("devicetree: each error has a text of its own") {
  CHECK_EQ(vtr::testing::error_text_fault(dt::error::too_short, dt::error::unbalanced), "");
  CHECK_EQ(
      vtr::testing::error_text_fault(dt::memory_error::too_many, dt::memory_error::bad_reservation),
      "");
}
