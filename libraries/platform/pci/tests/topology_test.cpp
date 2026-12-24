// pci::assign over the simulated configuration space: bus numbering, BAR sizing and
// placement, bridge windows, INTx routing and restore after a reset. Each case checks one
// behaviour; `layout_ok` is the oracle every assignment must satisfy (each resource inside
// the window or aperture above it, aligned, disjoint from its siblings; bus ranges nested;
// the registers holding what the topology says).
#include <vtr/pci/pci.hpp>
#include <vtr/pci/pcie.hpp>
#include <vtr/pci/testing/sim_config.hpp>
#include <vtr/pci/topology.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using pci::testing::bar_kind;

namespace {
using sim = pci::testing::sim_config<24>;
constexpr std::size_t none = sim::none;

// QEMU virt's host bridge apertures: I/O at bus 0 (64 KiB), 32-bit memory at 0x1000_0000,
// 64-bit memory at 512 GiB.
constexpr pci::resources virt_resources{
    {0, 0x10000}, {0x1000'0000, 0x2eff'0000}, {0x80'0000'0000, 0x80'0000'0000}, 0, 255};

// The same with 4 KiB of I/O that can be handed out and 256 MiB of 32-bit memory.
constexpr pci::resources virt_resources_small{
    {0, 0x2000}, {0x1000'0000, 0x1000'0000}, {0x80'0000'0000, 0x80'0000'0000}, 0, 255};

std::size_t root_port(sim& s, std::size_t parent, std::uint8_t dev) {
  const auto i = s.add(parent, dev, 0, 0x1b36, 0x000c, 0x060400, 1);
  s.bridge_windows(i, 16, 64);
  s.pcie(i, pci::port_type::root_port);
  return i;
}

// A topology as QEMU builds it for `-device pcie-root-port` and friends:
//   00:00.0 host bridge
//   00:01.0 root port -> 01:00.0 e1000e (BAR0, BAR1 128 KiB, BAR2 I/O 32, BAR3 16 KiB)
//   00:02.0 root port -> 02:00.0 PCIe-to-PCI bridge -> 03:01.0 virtio-net, 03:02.0 a NIC
//   00:03.0 root port, empty
//   00:04.0 root port -> 05:00.0 NVMe (64-bit 16 KiB, not prefetchable)
//   00:05.0, 00:05.1 a two-function device
struct virt_like {
  std::size_t host, rp1, nic, rp2, pcibr, vnet, other, rp3, rp4, nvme, mf0, mf1;
};
virt_like build(sim& s) {
  virt_like v{};
  v.host = s.add(none, 0, 0, 0x1b36, 0x0008, 0x060000);
  v.rp1 = root_port(s, none, 1);
  v.nic = s.add(v.rp1, 0, 0, 0x8086, 0x10d3, 0x020000);
  s.bar(v.nic, 0, 0x20000, bar_kind::mem32);
  s.bar(v.nic, 1, 0x20000, bar_kind::mem32);
  s.bar(v.nic, 2, 0x20, bar_kind::io);
  s.bar(v.nic, 3, 0x4000, bar_kind::mem32);
  s.pin(v.nic, 1);
  s.pcie(v.nic, pci::port_type::endpoint, 1, 1);
  v.rp2 = root_port(s, none, 2);
  v.pcibr = s.add(v.rp2, 0, 0, 0x1b36, 0x000e, 0x060400, 1);
  s.bridge_windows(v.pcibr, 16, 64);
  s.pcie(v.pcibr, pci::port_type::pcie_to_pci_bridge);
  s.bar(v.pcibr, 0, 0x100, bar_kind::mem64);
  v.vnet = s.add(v.pcibr, 1, 0, 0x1af4, 0x1000, 0x020000);
  s.bar(v.vnet, 0, 0x20, bar_kind::io);
  s.bar(v.vnet, 1, 0x1000, bar_kind::mem32);
  s.bar(v.vnet, 4, 0x4000, bar_kind::mem64_prefetch);
  s.pin(v.vnet, 1);
  v.other = s.add(v.pcibr, 2, 0, 0x8086, 0x100e, 0x020000);
  s.bar(v.other, 0, 0x20000, bar_kind::mem32);
  s.pin(v.other, 2);
  v.rp3 = root_port(s, none, 3);
  v.rp4 = root_port(s, none, 4);
  v.nvme = s.add(v.rp4, 0, 0, 0x1b36, 0x0010, 0x010802);
  s.bar(v.nvme, 0, 0x4000, bar_kind::mem64);
  s.pin(v.nvme, 1);
  v.mf0 = s.add(none, 5, 0, 0x1234, 0x0001, 0x088000);
  s.multifunction(v.mf0);
  s.bar(v.mf0, 0, 0x1000, bar_kind::mem32);
  v.mf1 = s.add(none, 5, 1, 0x1234, 0x0002, 0x088000);
  s.bar(v.mf1, 0, 0x1000, bar_kind::mem32);
  s.snapshot();
  return v;
}

// The aperture or window resource `r` of node i must lie in.
pci::aperture parent_range(const pci::topology_view& t, const pci::resources& r, std::size_t i,
                           pci::space k) {
  const auto p = t[i].parent;
  if (p == pci::node::none) {
    const pci::aperture* a[] = {&r.io, &r.memory, &r.prefetchable};
    return *a[static_cast<unsigned>(k)];
  }
  const auto& w = t[p].window[static_cast<unsigned>(k)];
  return w.assigned ? pci::aperture{w.base, w.size} : pci::aperture{};
}

bool inside(std::uint64_t base, std::uint64_t size, pci::aperture a) {
  return base >= a.base && size <= a.end() - base && base + size <= a.end();
}
bool overlap(std::uint64_t a, std::uint64_t as, std::uint64_t b, std::uint64_t bs) {
  return a < b + bs && b < a + as;
}

// Every resource of the topology, for the oracle.
template <class F>
void each_resource(const pci::topology_view& t, F&& f) {
  for (std::size_t i = 0; i < t.size(); ++i) {
    for (const auto& b : t[i].bar)
      if (b.present() && b.assigned)
        f(i, b);
    if (t[i].bridge())
      for (const auto& w : t[i].window)
        if (w.present() && w.assigned)
          f(i, w);
  }
}

void layout_ok(sim& s, const pci::topology_view& t, const pci::resources& r) {
  each_resource(t, [&](std::size_t i, const pci::resource& x) {
    CHECK(inside(x.base, x.size, parent_range(t, r, i, x.kind)));
    CHECK(x.base % x.align == 0);
    each_resource(t, [&](std::size_t j, const pci::resource& y) {
      if (&x != &y && t[i].parent == t[j].parent && x.kind == y.kind)
        CHECK(!overlap(x.base, x.size, y.base, y.size));
    });
  });
  for (std::size_t i = 0; i < t.size(); ++i) {
    const auto& n = t[i];
    // Reachable where the topology says, through the bus numbers programmed.
    std::size_t index = none;
    for (std::size_t j = 0; j < s.size(); ++j)
      if (s.reachable(j, n.addr))
        index = j;
    CHECK(index != none);
    if (n.parent != pci::node::none) {
      const auto& p = t[n.parent];
      CHECK(n.addr.bus == p.secondary);
      if (n.bridge() && n.secondary)
        CHECK(p.secondary < n.secondary && n.subordinate <= p.subordinate);
    }
    // The registers hold the assignment.
    pci::device<sim> d(s, n.addr);
    for (unsigned b = 0; b < 6; ++b)
      if (n.bar[b].present() && n.bar[b].assigned) {
        const std::uint64_t lo = d.read32(pci::reg::bar0 + 4 * b) &
                                 (n.bar[b].kind == pci::space::io ? 0xfffffffcu : 0xfffffff0u);
        const std::uint64_t hi = n.bar[b].is64 ? d.read32(pci::reg::bar0 + 4 * b + 4) : 0;
        CHECK_EQ(lo | hi << 32, n.bar[b].base);
      }
    if (n.bridge()) {
      CHECK_EQ(d.read8(pci::reg::secondary_bus), n.secondary);
      CHECK_EQ(d.read8(pci::reg::subordinate_bus), n.subordinate);
    }
  }
}

std::uint64_t mem_window_base(pci::device<sim>& d) {
  return std::uint64_t{d.read16(pci::reg::memory_base) & 0xfff0u} << 16;
}
std::uint64_t mem_window_limit(pci::device<sim>& d) {
  return (std::uint64_t{d.read16(pci::reg::memory_limit) & 0xfff0u} << 16) | 0xfffff;
}
} // namespace

TEST_CASE("pci topology: buses are numbered depth first through root ports and bridges") {
  static sim s;
  const auto v = build(s);
  static pci::topology<24> t;
  const auto res = pci::assign(s, virt_resources, t);
  CHECK(res.complete());
  CHECK_EQ(res.functions, 12u);
  CHECK_EQ(res.bridges, 5u);
  CHECK_EQ(res.last_bus, 5u);
  const auto node_of = [&](std::uint8_t b, std::uint8_t d) -> const pci::node& {
    return t[*t.find({b, d, 0})];
  };
  CHECK_EQ(node_of(0, 1).secondary, 1);
  CHECK_EQ(node_of(0, 1).subordinate, 1);
  CHECK_EQ(node_of(0, 2).secondary, 2);
  CHECK_EQ(node_of(0, 2).subordinate, 3); // the PCIe-to-PCI bridge's bus 3 below it
  CHECK_EQ(node_of(2, 0).secondary, 3);
  CHECK_EQ(node_of(2, 0).subordinate, 3);
  CHECK_EQ(node_of(0, 3).secondary, 4); // empty: a bus of its own all the same
  CHECK_EQ(node_of(0, 3).subordinate, 4);
  CHECK_EQ(node_of(0, 4).secondary, 5);
  CHECK(t.find({3, 1, 0}).has_value());
  CHECK(t.find({3, 2, 0}).has_value());
  CHECK(t.find({5, 0, 0}).has_value());
  CHECK(t.find({0, 5, 1}).has_value());
  CHECK(s.reachable(v.vnet, {3, 1, 0}));
  layout_ok(s, t, virt_resources);
}

TEST_CASE(
    "pci topology: bus numbers firmware left in bridges are cleared before any bus is scanned") {
  static sim s;
  const auto v = build(s);
  // Both root ports with devices claim bus 1 (stale numbers): until each is renumbered a
  // request to bus 1 would reach two bridges.
  for (const auto b : {v.rp1, v.rp4})
    s.set32(b, pci::reg::primary_bus, 0x00010100);
  static pci::topology<24> t;
  const auto res = pci::assign(s, virt_resources, t);
  CHECK(res.complete());
  CHECK_EQ(res.functions, 12u);
  CHECK(s.reachable(v.nic, {1, 0, 0}));
  CHECK(s.reachable(v.nvme, {5, 0, 0}));
  layout_ok(s, t, virt_resources);
}

TEST_CASE("pci topology: BARs are placed inside their bridge's window, aligned and disjoint") {
  static sim s;
  const auto v = build(s);
  static pci::topology<24> t;
  CHECK(pci::assign(s, virt_resources, t).complete());
  layout_ok(s, t, virt_resources);
  // The root port's memory window covers the NIC's three memory BARs (128 + 128 + 16 KiB,
  // rounded to 1 MiB) and the bridge forwards it.
  const auto& rp1 = t[*t.find({0, 1, 0})];
  CHECK_EQ(rp1.window[1].size, 0x10'0000u);
  pci::device<sim> d(s, {0, 1, 0});
  CHECK_EQ(mem_window_base(d), rp1.window[1].base);
  CHECK_EQ(mem_window_limit(d), rp1.window[1].base + rp1.window[1].size - 1);
  CHECK(d.read16(pci::reg::command) & pci::cmd::memory);
  CHECK(d.read16(pci::reg::command) & pci::cmd::bus_master);
  // The functions themselves are left with decoding off for their drivers.
  pci::device<sim> nic(s, {1, 0, 0});
  CHECK_EQ(nic.read16(pci::reg::command) & (pci::cmd::memory | pci::cmd::io), 0);
  // Every function the topology recorded got every BAR.
  for (const auto& n : t)
    CHECK(n.complete());
  (void)v;
}

TEST_CASE("pci topology: a window is aligned to its largest BAR, so the BAR's alignment holds") {
  static sim s;
  s.clear();
  const auto rp = root_port(s, none, 1);
  const auto dev = s.add(rp, 0, 0, 0x1234, 0x5678, 0x020000);
  s.bar(dev, 0, 0x10'0000, bar_kind::mem32); // 1 MiB
  s.bar(dev, 1, 0x40'0000, bar_kind::mem32); // 4 MiB
  s.bar(dev, 2, 0x1000, bar_kind::mem32);    // 4 KiB
  const auto rp2 = root_port(s, none, 2);    // takes the space just after
  const auto dev2 = s.add(rp2, 0, 0, 0x1234, 0x5678, 0x020000);
  s.bar(dev2, 0, 0x10'0000, bar_kind::mem32);
  s.snapshot();
  static pci::topology<8> t;
  // An aperture that starts 1 MiB past a 4 MiB boundary: the 4 MiB BAR's window must not
  // start there.
  const pci::resources r{{}, {0x1010'0000, 0x100'0000}, {}, 0, 255};
  CHECK(pci::assign(s, r, t).complete());
  const auto& w = t[*t.find({0, 1, 0})].window[1];
  CHECK_EQ(w.align, 0x40'0000u);
  CHECK_EQ(w.base % 0x40'0000, 0u);
  CHECK_EQ(w.size, 0x60'0000u);                        // 4 + 1 MiB + 4 KiB, rounded to 1 MiB
  CHECK_EQ(t[*t.find({1, 0, 0})].bar[1].base, w.base); // the largest first
  layout_ok(s, t, r);
}

TEST_CASE("pci topology: 64-bit prefetchable BARs go above 4 GiB through 64-bit windows") {
  static sim s;
  const auto v = build(s);
  static pci::topology<24> t;
  CHECK(pci::assign(s, virt_resources, t).complete());
  const auto& vnet = t[*t.find({3, 1, 0})];
  CHECK(vnet.bar[4].kind == pci::space::prefetchable);
  CHECK(vnet.bar[4].base >= 0x80'0000'0000u);
  // The NVMe BAR is 64-bit but not prefetchable: below 4 GiB, in the memory window.
  const auto& nvme = t[*t.find({5, 0, 0})];
  CHECK(nvme.bar[0].kind == pci::space::memory);
  CHECK(nvme.bar[0].base < 0x1'0000'0000u);
  // Both bridges above the virtio function forward it, through the upper registers.
  for (const pci::address b : {pci::address{0, 2, 0}, pci::address{2, 0, 0}}) {
    pci::device<sim> d(s, b);
    const auto& w = t[*t.find(b)].window[2];
    CHECK(w.assigned);
    CHECK_EQ(d.read32(pci::reg::prefetch_base_upper), static_cast<std::uint32_t>(w.base >> 32));
    CHECK_EQ(d.read32(pci::reg::prefetch_limit_upper),
             static_cast<std::uint32_t>((w.base + w.size - 1) >> 32));
    CHECK_EQ(std::uint64_t{d.read16(pci::reg::prefetch_base) & 0xfff0u} << 16,
             w.base & 0xffff'ffffu);
  }
  layout_ok(s, t, virt_resources);
  (void)v;
}

TEST_CASE(
    "pci topology: behind a 32-bit prefetchable window a 64-bit prefetchable BAR takes memory") {
  static sim s;
  s.clear();
  const auto rp = s.add(none, 1, 0, 0x1b36, 0x000c, 0x060400, 1);
  s.bridge_windows(rp, 0, 32); // prefetchable, but 32-bit: cannot reach 512 GiB
  s.pcie(rp, pci::port_type::root_port);
  const auto dev = s.add(rp, 0, 0, 0x1af4, 0x1041, 0x020000);
  s.bar(dev, 4, 0x4000, bar_kind::mem64_prefetch);
  s.snapshot();
  static pci::topology<4> t;
  CHECK(pci::assign(s, virt_resources, t).complete());
  const auto& n = t[*t.find({1, 0, 0})];
  CHECK(n.bar[4].kind == pci::space::memory);
  CHECK(n.bar[4].base < 0x1'0000'0000u);
  CHECK(!t[*t.find({0, 1, 0})].window[2].present());
  layout_ok(s, t, virt_resources);
}

TEST_CASE("pci topology: a BAR of 8 GiB is placed on an 8 GiB boundary of the 64-bit aperture") {
  static sim s;
  s.clear();
  const auto rp = root_port(s, none, 1);
  const auto dev = s.add(rp, 0, 0, 0x10de, 0x1234, 0x030000);
  s.bar(dev, 0, 0x2'0000'0000, bar_kind::mem64_prefetch);
  s.snapshot();
  static pci::topology<4> t;
  const pci::resources r{{}, {0x1000'0000, 0x1000'0000}, {0x81'0000'0000, 0x10'0000'0000}, 0, 255};
  CHECK(pci::assign(s, r, t).complete());
  const auto& b = t[*t.find({1, 0, 0})].bar[0];
  CHECK_EQ(b.size, 0x2'0000'0000u);
  CHECK_EQ(b.base % 0x2'0000'0000u, 0u);
  CHECK(b.base >= 0x81'0000'0000u);
  pci::device<sim> d(s, {1, 0, 0});
  CHECK_EQ(d.read_bar(0).base.value, b.base);
  layout_ok(s, t, r);
}

TEST_CASE("pci topology: I/O BARs get ports from 0x1000 to 64 KiB through bridges' I/O windows") {
  static sim s;
  const auto v = build(s);
  static pci::topology<24> t;
  CHECK(pci::assign(s, virt_resources, t).complete());
  const auto& nic = t[*t.find({1, 0, 0})];
  CHECK(nic.bar[2].kind == pci::space::io);
  CHECK(nic.bar[2].base >= 0x1000u);
  CHECK(nic.bar[2].base + nic.bar[2].size <= 0x10000u);
  const auto& rp1 = t[*t.find({0, 1, 0})];
  CHECK_EQ(rp1.window[0].size, 0x1000u); // one 4 KiB granule
  pci::device<sim> d(s, {0, 1, 0});
  CHECK_EQ(std::uint64_t{d.read8(pci::reg::io_base) & 0xf0u} << 8, rp1.window[0].base);
  CHECK(d.read16(pci::reg::command) & pci::cmd::io);
  layout_ok(s, t, virt_resources);
  (void)v;
}

TEST_CASE("pci topology: an I/O BAR behind a bridge without an I/O window gets no address") {
  static sim s;
  s.clear();
  const auto rp = s.add(none, 1, 0, 0x1b36, 0x000c, 0x060400, 1);
  s.bridge_windows(rp, 0, 64); // no I/O window
  s.pcie(rp, pci::port_type::root_port);
  const auto dev = s.add(rp, 0, 0, 0x8086, 0x10d3, 0x020000);
  s.bar(dev, 0, 0x20000, bar_kind::mem32);
  s.bar(dev, 2, 0x20, bar_kind::io);
  s.snapshot();
  static pci::topology<4> t;
  const auto res = pci::assign(s, virt_resources, t);
  CHECK_EQ(res.unassigned, 1u);
  CHECK(!res.complete());
  const auto& n = t[*t.find({1, 0, 0})];
  CHECK(n.bar[0].assigned);
  CHECK(!n.bar[2].assigned);
  CHECK(!n.complete());
  layout_ok(s, t, virt_resources);
}

TEST_CASE("pci topology: I/O stays in 0x1000 to 64 KiB and memory below 4 GiB, whatever the "
          "apertures") {
  static sim s;
  s.clear();
  // Three 16 KiB I/O BARs and a small one (0x4000 to 0x10000 holds the three, placed
  // first; the small one comes after them, at 64 KiB) and two 1 GiB 32-bit BARs (one
  // fits between 3 and 4 GiB), on the root bus.
  const auto a = s.add(none, 1, 0, 0x1234, 1, 0x020000);
  s.bar(a, 0, 0x4000, bar_kind::io);
  s.bar(a, 1, 0x4000'0000, bar_kind::mem32);
  const auto b = s.add(none, 2, 0, 0x1234, 2, 0x020000);
  s.bar(b, 0, 0x4000, bar_kind::io);
  s.bar(b, 1, 0x4000'0000, bar_kind::mem32);
  const auto c = s.add(none, 3, 0, 0x1234, 3, 0x020000);
  s.bar(c, 0, 0x20, bar_kind::io);
  s.bar(c, 1, 0x4000, bar_kind::io);
  s.snapshot();
  // Apertures reaching past both limits: I/O from 0 to 1 MiB, memory from 3 GiB to 5 GiB.
  const pci::resources wide{{0, 0x10'0000}, {0xc000'0000, 0x8000'0000}, {}, 0, 255};
  static pci::topology<4> t;
  const auto res = pci::assign(s, wide, t);
  CHECK_EQ(res.unassigned, 2u); // one I/O BAR and one memory BAR have no room
  unsigned io = 0, mem = 0;
  for (const auto& n : t)
    for (const auto& x : n.bar) {
      if (!x.present() || !x.assigned)
        continue;
      if (x.kind == pci::space::io) {
        ++io;
        CHECK(x.base >= 0x1000u);
        CHECK(x.base + x.size <= 0x10000u);
      } else {
        ++mem;
        CHECK(x.base + x.size <= 0x1'0000'0000u);
      }
    }
  CHECK_EQ(io, 3u);
  CHECK_EQ(mem, 1u);
}

TEST_CASE("pci topology: a BAR that does not fit is counted and left out; smaller ones still fit") {
  static sim s;
  s.clear();
  const auto a = s.add(none, 1, 0, 0x1234, 1, 0x020000);
  s.bar(a, 0, 0x100'0000, bar_kind::mem32); // 16 MiB: more than the aperture
  s.bar(a, 1, 0x1000, bar_kind::mem32);
  const auto rp = root_port(s, none, 2);
  const auto b = s.add(rp, 0, 0, 0x1234, 2, 0x020000);
  s.bar(b, 0, 0x8'0000, bar_kind::mem32);
  s.snapshot();
  static pci::topology<4> t;
  const pci::resources r{{}, {0x1000'0000, 0x40'0000}, {}, 0, 255};
  const auto res = pci::assign(s, r, t);
  CHECK_EQ(res.unassigned, 1u);
  const auto& na = t[*t.find({0, 1, 0})];
  CHECK(!na.bar[0].assigned);
  CHECK(na.bar[1].assigned);
  CHECK(t[*t.find({1, 0, 0})].bar[0].assigned);
  layout_ok(s, t, r);
}

TEST_CASE("pci topology: a window too large for the aperture takes everything below it out") {
  static sim s;
  s.clear();
  const auto rp = root_port(s, none, 1);
  const auto dev = s.add(rp, 0, 0, 0x1234, 2, 0x020000);
  s.bar(dev, 0, 0x80'0000, bar_kind::mem32);
  s.bar(dev, 1, 0x1000, bar_kind::mem32);
  s.snapshot();
  static pci::topology<4> t;
  const pci::resources r{{}, {0x1000'0000, 0x40'0000}, {}, 0, 255};
  const auto res = pci::assign(s, r, t);
  CHECK_EQ(res.unassigned, 2u);
  const auto& w = t[*t.find({0, 1, 0})].window[1];
  CHECK(!w.assigned);
  pci::device<sim> d(s, {0, 1, 0});
  CHECK(mem_window_base(d) > mem_window_limit(d)); // closed
  CHECK_EQ(d.read16(pci::reg::command) & pci::cmd::memory, 0);
  layout_ok(s, t, r);
}

TEST_CASE(
    "pci topology: a bridge whose own BAR got no address decodes and forwards none of its kind") {
  for (const bool in_memory : {true, false}) {
    static sim s;
    s.clear();
    const auto rp = root_port(s, none, 1);
    if (in_memory)
      s.bar(rp, 0, 0x4000'0000, bar_kind::mem32); // 1 GiB: more than the aperture
    else
      s.bar(rp, 0, 0x2000, bar_kind::io); // 8 KiB: more than there is
    const auto dev = s.add(rp, 0, 0, 0x1234, 2, 0x020000);
    s.bar(dev, 0, 0x1000, bar_kind::mem32);
    s.bar(dev, 1, 0x20, bar_kind::io);
    s.bar(dev, 2, 0x4000, bar_kind::mem64_prefetch);
    s.snapshot();
    static pci::topology<4> t;
    const auto res = pci::assign(s, virt_resources_small, t);
    CHECK_EQ(res.unassigned, in_memory ? 3u : 2u); // the bridge's, and what is below
    const auto& below = t[*t.find({1, 0, 0})];
    CHECK_EQ(below.bar[0].assigned, !in_memory);
    CHECK_EQ(below.bar[1].assigned, in_memory);
    CHECK_EQ(below.bar[2].assigned, !in_memory);
    pci::device<sim> d(s, {0, 1, 0});
    const auto command = d.read16(pci::reg::command);
    CHECK_EQ((command & pci::cmd::memory) != 0, !in_memory);
    CHECK_EQ((command & pci::cmd::io) != 0, in_memory);
    layout_ok(s, t, virt_resources_small);
  }
}

TEST_CASE("pci topology: a bridge with nothing below it has every window closed") {
  static sim s;
  const auto v = build(s);
  static pci::topology<24> t;
  CHECK(pci::assign(s, virt_resources, t).complete());
  const auto& rp3 = t[*t.find({0, 3, 0})];
  for (const auto& w : rp3.window)
    CHECK(!w.present());
  pci::device<sim> d(s, {0, 3, 0});
  CHECK(mem_window_base(d) > mem_window_limit(d));
  CHECK((d.read8(pci::reg::io_base) & 0xf0) > (d.read8(pci::reg::io_limit) & 0xf0));
  CHECK((d.read16(pci::reg::prefetch_base) & 0xfff0) >
        (d.read16(pci::reg::prefetch_limit) & 0xfff0));
  CHECK_EQ(d.read16(pci::reg::command) & (pci::cmd::io | pci::cmd::memory), 0);
  (void)v;
}

TEST_CASE("pci topology: a function reading all ones is absent; the rest is still enumerated") {
  static sim s;
  const auto v = build(s);
  s.fail(v.rp2); // the root port (and so everything below it) answers all ones
  s.fail(v.mf1);
  static pci::topology<24> t;
  const auto res = pci::assign(s, virt_resources, t);
  CHECK(res.complete());
  CHECK_EQ(res.functions, 7u); // 12 less the root port, the three below it, and 00:05.1
  CHECK(!t.find({0, 2, 0}).has_value());
  CHECK(!t.find({0, 5, 1}).has_value());
  CHECK(t.find({0, 5, 0}).has_value());
  CHECK(t.find({3, 0, 0}).has_value()); // NVMe, renumbered: bus 3 now
  layout_ok(s, t, virt_resources);
}

TEST_CASE("pci topology: functions past the topology's capacity are counted, and route nothing") {
  static sim s;
  const auto v = build(s);
  static pci::topology<3> t;
  const auto res = pci::assign(s, virt_resources, t);
  CHECK_EQ(res.functions, 3u);
  CHECK(res.dropped > 0u);
  CHECK(!res.complete());
  // Dropped bridges have their bus numbers cleared: nothing below them is reachable.
  pci::device<sim> rp4(s, {0, 4, 0});
  CHECK_EQ(rp4.read8(pci::reg::secondary_bus), 0);
  CHECK_EQ(rp4.read16(pci::reg::command) & (pci::cmd::memory | pci::cmd::bus_master), 0);
  layout_ok(s, t, virt_resources);
  (void)v;
}

TEST_CASE("pci topology: bridges past the last bus number are closed and counted") {
  static sim s;
  const auto v = build(s);
  static pci::topology<24> t;
  pci::resources r = virt_resources;
  r.last_bus = 2; // buses 1 and 2 only
  const auto res = pci::assign(s, r, t);
  CHECK_EQ(res.bus_overflow, 3u); // the PCIe-to-PCI bridge, root ports 3 and 4
  CHECK_EQ(res.last_bus, 2u);
  CHECK(t.find({1, 0, 0}).has_value());
  CHECK(!t.find({3, 1, 0}).has_value());
  pci::device<sim> rp4(s, {0, 4, 0});
  CHECK_EQ(rp4.read8(pci::reg::secondary_bus), 0);
  layout_ok(s, t, r);
  (void)v;
}

TEST_CASE("pci topology: below a root port only device 0 is scanned") {
  static sim s;
  s.clear();
  const auto rp = root_port(s, none, 1);
  // A function that answers every device number (it ignores the field, as some do on a
  // link where only device 0 is expected): found once, not 32 times.
  const auto dev = s.add(rp, 0, 0, 0x1234, 1, 0x020000);
  s.at(dev).any_device = true;
  s.bar(dev, 0, 0x1000, bar_kind::mem32);
  // Below a conventional bridge, every device number.
  const auto br = s.add(none, 2, 0, 0x1b36, 0x0001, 0x060400, 1);
  s.add(br, 0, 0, 0x1234, 2, 0x020000);
  s.add(br, 7, 0, 0x1234, 3, 0x020000);
  s.snapshot();
  static pci::topology<40> t;
  const auto res = pci::assign(s, virt_resources, t);
  CHECK_EQ(res.functions, 5u);
  CHECK(res.complete());
  CHECK(t.find({1, 0, 0}).has_value());
  CHECK(!t.find({1, 1, 0}).has_value());
  CHECK(t.find({2, 7, 0}).has_value());
}

TEST_CASE("pci topology: functions 1 to 7 are scanned only when function 0 says multifunction") {
  static sim s;
  s.clear();
  const auto a = s.add(none, 1, 0, 0x1234, 1, 0x020000);
  s.add(none, 1, 3, 0x1234, 2, 0x020000); // function 3 without the multifunction bit on 0
  const auto b = s.add(none, 2, 0, 0x1234, 3, 0x020000);
  s.multifunction(b);
  s.add(none, 2, 6, 0x1234, 4, 0x020000);
  s.snapshot();
  static pci::topology<8> t;
  pci::assign(s, virt_resources, t);
  CHECK(t.find({0, 1, 0}).has_value());
  CHECK(!t.find({0, 1, 3}).has_value());
  CHECK(t.find({0, 2, 6}).has_value());
  (void)a;
}

TEST_CASE("pci topology: INTx turns at every bridge by the device number below it") {
  static sim s;
  const auto v = build(s);
  static pci::topology<24> t;
  pci::assign(s, virt_resources, t);
  // 01:00.0 INTA, device 0 below root port 00:01.0: INTA at 00:01.0.
  auto r = t.intx(*t.find({1, 0, 0}));
  REQUIRE(r.has_value());
  CHECK(r->root == pci::address{0, 1, 0});
  CHECK_EQ(r->pin, 1);
  // 03:01.0 INTA: INTB at the PCIe-to-PCI bridge 02:00.0 (device 1), then INTB at 00:02.0.
  r = t.intx(*t.find({3, 1, 0}));
  REQUIRE(r.has_value());
  CHECK(r->root == pci::address{0, 2, 0});
  CHECK_EQ(r->pin, 2);
  // 03:02.0 INTB: (2 - 1 + 2) mod 4 + 1 = INTD.
  r = t.intx(*t.find({3, 2, 0}));
  REQUIRE(r.has_value());
  CHECK_EQ(r->pin, 4);
  // A root-bus function's pin is its own; no pin, no route.
  r = t.intx(*t.find({0, 5, 0}));
  CHECK(!r.has_value());
  s.pin(v.mf0, 3);
  pci::assign(s, virt_resources, t);
  r = t.intx(*t.find({0, 5, 0}));
  REQUIRE(r.has_value());
  CHECK(r->root == pci::address{0, 5, 0});
  CHECK_EQ(r->pin, 3);
  s.pin(v.mf0, 5); // out of range: none
  pci::assign(s, virt_resources, t);
  CHECK(!t.intx(*t.find({0, 5, 0})).has_value());
}

TEST_CASE("pci topology: restore programs a subtree again after its secondary bus reset") {
  static sim s;
  const auto v = build(s);
  static pci::topology<24> t;
  CHECK(pci::assign(s, virt_resources, t).complete());
  const std::size_t rp2 = *t.find({0, 2, 0});
  pci::device<sim> port(s, {0, 2, 0});
  std::uint64_t clock = 0;
  const auto state = pci::reset_secondary_bus(
      port, [&] { return clock; },
      [&](std::uint64_t us) {
        clock += us;
        s.now = clock;
      });
  CHECK(state == pci::reset_state::done);
  // Everything below the port is back at its reset values: the bridge below routes
  // nothing, so the virtio function cannot be reached.
  CHECK(!s.reachable(v.vnet, {3, 1, 0}));
  CHECK_EQ(t.restore(s, rp2), 0u);
  CHECK(s.reachable(v.vnet, {3, 1, 0}));
  layout_ok(s, t, virt_resources);
  // The functions outside the subtree were not touched.
  CHECK(s.reachable(v.nic, {1, 0, 0}));
}

namespace {
// A switch below a root port, as QEMU's x3130 is or a dock's: the upstream port, two
// downstream ports, a disk behind the first and a network card behind the second.
//   00:01.0 root port -> 01:00.0 upstream port -> 02:00.0 -> 03:00.0 disk
//                                                 02:01.0 -> 04:00.0 card
struct switched {
  std::size_t root, upstream, first, second, disk, card;
};
constexpr pci::address disk_at{3, 0, 0}, card_at{4, 0, 0};
constexpr std::uint64_t never = ~std::uint64_t{0} / 2;

switched build_switch(sim& s) {
  s.clear();
  switched parts{};
  const auto port = [&](std::size_t parent, std::uint8_t dev, pci::port_type type) {
    const auto i = s.add(parent, dev, 0, 0x104c, 0x8232, 0x060400, 1);
    s.bridge_windows(i, 16, 64);
    s.pcie(i, type);
    return i;
  };
  parts.root = port(none, 1, pci::port_type::root_port);
  parts.upstream = port(parts.root, 0, pci::port_type::upstream_port);
  parts.first = port(parts.upstream, 0, pci::port_type::downstream_port);
  parts.second = port(parts.upstream, 1, pci::port_type::downstream_port);
  parts.disk = s.add(parts.first, 0, 0, 0x1b36, 0x0010, 0x010802);
  s.bar(parts.disk, 0, 0x4000, bar_kind::mem64);
  s.pcie(parts.disk, pci::port_type::endpoint);
  parts.card = s.add(parts.second, 0, 0, 0x8086, 0x10d3, 0x020000);
  s.bar(parts.card, 0, 0x20000, bar_kind::mem32);
  s.pcie(parts.card, pci::port_type::endpoint);
  s.snapshot();
  return parts;
}

// Assigns, resets everything below the root port and restores it by the stepper; what is
// left unanswered, and the microseconds the restore took.
struct restored {
  unsigned missing = 0, polls = 0;
  std::uint64_t took = 0;
};
restored reset_and_restore(sim& s, pci::topology<24>& found, std::size_t root) {
  pci::device<sim> port(s, found[root].addr);
  const auto now = [&] { return s.now; };
  const auto sleep = [&](std::uint64_t us) { s.now += us; };
  CHECK(pci::reset_secondary_bus(port, now, sleep) == pci::reset_state::done);
  const std::uint64_t start = s.now;
  pci::subtree_restore<sim> restoring(s, found, root, s.now);
  restored out;
  while (const auto next = restoring.poll(s.now)) {
    if (++out.polls > 100'000)
      break; // one that never finishes fails here rather than hanging
    if (*next > s.now)
      s.now = *next;
  }
  CHECK(restoring.finished());
  out.missing = restoring.missing();
  out.took = s.now - start;
  return out;
}
} // namespace

TEST_CASE("pci topology: a restore without waiting counts what is not ready behind a switch") {
  static sim s;
  const auto parts = build_switch(s);
  static pci::topology<24> found;
  REQUIRE(pci::assign(s, virt_resources, found).complete());
  const std::size_t root = *found.find({0, 1, 0});
  s.at(parts.card).ready_after_reset = 400'000;
  pci::device<sim> port(s, {0, 1, 0});
  CHECK(pci::reset_secondary_bus(
            port, [&] { return s.now; }, [&](std::uint64_t us) { s.now += us; }) ==
        pci::reset_state::done); // the switch answers; the card does not yet
  CHECK_EQ(found.restore(s, root), 1u);
  s.now += 400'000;
  CHECK_EQ(found.restore(s, root), 0u);
  layout_ok(s, found, virt_resources);
}

TEST_CASE("pci topology: the restore by levels waits for the devices behind a switch") {
  static sim s;
  const auto parts = build_switch(s);
  static pci::topology<24> found;
  REQUIRE(pci::assign(s, virt_resources, found).complete());
  const std::size_t root = *found.find({0, 1, 0});
  s.at(parts.disk).ready_after_reset = 300'000;
  s.at(parts.card).ready_after_reset = 700'000; // of which the reset takes 100 ms
  const auto result = reset_and_restore(s, found, root);
  CHECK_EQ(result.missing, 0u);
  CHECK(result.took >= 600'000u);
  CHECK(result.took < 610'000u); // no longer than the slowest device
  CHECK(result.polls < 700u);    // a poll a millisecond, not a spin
  CHECK(s.reachable(parts.disk, disk_at));
  CHECK(s.reachable(parts.card, card_at));
  layout_ok(s, found, virt_resources);
  // Retries are visible at the root port only while it waits.
  CHECK_EQ(s.get32(parts.root, 0x40 + pci::pcie_reg::root_control) & (1u << 4), 0u);
}

TEST_CASE("pci topology: the restore by levels gives a device 100 ms after its link is up") {
  static sim s;
  const auto parts = build_switch(s);
  static pci::topology<24> found;
  REQUIRE(pci::assign(s, virt_resources, found).complete());
  s.at(parts.second).link_at = 500'000; // a link that trains long after the reset
  const auto result = reset_and_restore(s, found, *found.find({0, 1, 0}));
  CHECK_EQ(result.missing, 0u);
  CHECK(s.now >= 600'000u);
  CHECK(s.now < 610'000u);
}

TEST_CASE("pci topology: the restore by levels gives up on a device that never answers") {
  static sim s;
  const auto parts = build_switch(s);
  static pci::topology<24> found;
  REQUIRE(pci::assign(s, virt_resources, found).complete());
  const std::size_t root = *found.find({0, 1, 0});
  s.at(parts.card).ready_after_reset = never;
  auto result = reset_and_restore(s, found, root);
  CHECK_EQ(result.missing, 1u);
  CHECK(result.took >= 1'100'000u); // the settle time and the ready bound, once
  CHECK(result.took < 1'110'000u);
  // Its neighbour has its address again.
  pci::device<sim> disk(s, disk_at);
  CHECK_EQ(disk.read_bar(0).base.value, found[*found.find(disk_at)].bar[0].base);

  // A port that is gone: it and the card behind it are counted, and only it is waited for.
  s.at(parts.card).ready_after_reset = 0;
  s.at(parts.second).ready_after_reset = never;
  result = reset_and_restore(s, found, root);
  CHECK_EQ(result.missing, 2u);
  CHECK(result.took < 1'210'000u);
  CHECK(s.reachable(parts.disk, disk_at));
}

TEST_CASE("pci topology: the restore by levels waits a second behind a conventional bridge") {
  static sim s;
  s.clear();
  const auto v = build(s);
  static pci::topology<24> found;
  REQUIRE(pci::assign(s, virt_resources, found).complete());
  const auto result = reset_and_restore(s, found, *found.find({0, 2, 0}));
  CHECK_EQ(result.missing, 0u);
  CHECK(result.took >= 1'000'000u);
  CHECK(result.took < 1'010'000u);
  CHECK(s.reachable(v.vnet, {3, 1, 0}));
  layout_ok(s, found, virt_resources);
}

TEST_CASE("pci topology: the blocking restore sleeps through the same levels") {
  static sim s;
  const auto parts = build_switch(s);
  static pci::topology<24> found;
  REQUIRE(pci::assign(s, virt_resources, found).complete());
  s.at(parts.card).ready_after_reset = 700'000;
  pci::device<sim> port(s, {0, 1, 0});
  unsigned sleeps = 0;
  const auto now = [&] { return s.now; };
  const auto sleep = [&](std::uint64_t us) {
    ++sleeps;
    s.now += us;
  };
  CHECK(pci::reset_secondary_bus(port, now, sleep) == pci::reset_state::done);
  CHECK_EQ(pci::restore_subtree(s, found, *found.find({0, 1, 0}), now, sleep), 0u);
  CHECK(sleeps < 1'000u);
  CHECK(s.reachable(parts.card, card_at));
  layout_ok(s, found, virt_resources);
}

TEST_CASE("pci topology: the host bridge's windows become resources") {
  using vtr::bus_addr, vtr::phys_addr;
  pci::host_bridge b;
  CHECK(b.add({bus_addr{0}, phys_addr{0x3eff'0000}, 0x1'0000}, pci::window_kind::io));
  CHECK(b.add({bus_addr{0xf000'0000}, phys_addr{0xf000'0000}, 0x2000'0000})); // past 4 GiB
  CHECK(b.add({bus_addr{0x80'0000'0000}, phys_addr{0x80'0000'0000}, 0x80'0000'0000},
              pci::window_kind::memory64));
  const auto r = pci::resources_of(b, 0, 15);
  CHECK_EQ(r.io.base, 0u);
  CHECK_EQ(r.io.size, 0x1'0000u);
  CHECK_EQ(r.memory.base, 0xf000'0000u);
  CHECK_EQ(r.memory.size, 0x1000'0000u); // clipped at 4 GiB
  CHECK_EQ(r.prefetchable.base, 0x80'0000'0000u);
  CHECK_EQ(r.last_bus, 15u);
  // I/O is translated only through the I/O window, memory only through memory windows.
  CHECK(b.io_to_phys(bus_addr{0x1000}, 0x20) == phys_addr{0x3eff'1000});
  CHECK(!b.to_phys(bus_addr{0x1000}, 0x20).has_value());
  CHECK(!b.io_to_phys(bus_addr{0xf000'0000}, 0x20).has_value());
  CHECK(pci::resources_of(b, 3, 1).last_bus == 3); // a range that runs backwards: one bus
}
