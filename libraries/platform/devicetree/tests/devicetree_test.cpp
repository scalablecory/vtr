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
  const std::string path = std::string(__FILE__).substr(0, std::string(__FILE__).rfind('/')) +
                           "/../fuzz/corpus/qemu_virt";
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
