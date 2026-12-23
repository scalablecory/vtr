#include <algorithm>
#include <cstring>
#include <iterator>
#include <vtr/pci/pci.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
// A tiny simulated configuration space: two functions on bus 0, a bridge to bus 1 with one
// function, BAR sizing semantics and a capability list with MSI-X.
struct fake_fn {
  bool present = false;
  std::uint32_t cfg[64]{};
  std::uint64_t bar_size[6]{};
};
struct fake_config {
  fake_fn fns[2][32][8];
  fake_fn* find(pci::address a) {
    return a.bus < 2 && fns[a.bus][a.device][a.function].present ? &fns[a.bus][a.device][a.function]
                                                                 : nullptr;
  }
  std::uint32_t read32(pci::address a, std::uint16_t off) {
    auto* f = find(a);
    return f ? f->cfg[off / 4] : 0xffffffffu;
  }
  void write32(pci::address a, std::uint16_t off, std::uint32_t v) {
    auto* f = find(a);
    if (!f)
      return;
    unsigned i = off / 4;
    if (i >= 4 && i < 10 && (f->cfg[1] & 3) == 0 && v == ~0u) {
      // sizing write: return the size mask (preserving the type bits)
      unsigned b = i - 4;
      std::uint32_t type = f->cfg[i] & 0xf;
      std::uint64_t sz = f->bar_size[b];
      if (sz) {
        f->cfg[i] = static_cast<std::uint32_t>(~(sz - 1)) | type;
      } else if (b > 0 && f->bar_size[b - 1] && ((f->cfg[i - 1] >> 1) & 3) == 2) {
        f->cfg[i] = static_cast<std::uint32_t>(~(f->bar_size[b - 1] - 1) >> 32);
      } else {
        f->cfg[i] = 0;
      }
      return;
    }
    if (i == 1) // status is write-1-to-clear
      v = (v & 0xffffu) | ((f->cfg[1] & ~v) & 0xffff0000u);
    f->cfg[i] = v;
  }
};
} // namespace

TEST_CASE("pci: ECAM access addresses bus, device, function and offset; outside reads all ones") {
  // Two buses of window (2 MiB), as 32-bit words.
  static std::uint32_t window[(2u << 20) / 4];
  pci::ecam_access e{window, 2};
  e.write32({1, 3, 2}, 0x10, 0xabcd1234u);
  CHECK_EQ(window[((1u << 20) | (3u << 15) | (2u << 12) | 0x10) / 4], 0xabcd1234u);
  CHECK_EQ(e.read32({1, 3, 2}, 0x10), 0xabcd1234u);
  window[((0u << 20) | (31u << 15) | (7u << 12) | 0xffc) / 4] = 7;
  CHECK_EQ(e.read32({0, 31, 7}, 0xffc), 7u);
  CHECK_EQ(e.read32({0, 31, 7}, 0xffe), 7u); // the dword holding the offset
  // Past the window: no device, and writes go nowhere.
  CHECK_EQ(e.read32({2, 0, 0}, 0), 0xffffffffu);
  e.write32({2, 0, 0}, 0, 1);
  CHECK_EQ(e.read32({0, 32, 0}, 0), 0xffffffffu);
  CHECK_EQ(e.read32({0, 0, 8}, 0), 0xffffffffu);
  CHECK_EQ(e.read32({0, 0, 0}, 4096), 0xffffffffu);
  pci::ecam_access none{};
  CHECK_EQ(none.read32({0, 0, 0}, 0), 0xffffffffu);
  // Enumeration over ECAM: one function at 0:1.0.
  std::fill(std::begin(window), std::end(window), 0xffffffffu);
  window[(1u << 15) / 4] = 0x10001af4u; // virtio vendor, device 0x1000
  window[((1u << 15) + 0xc) / 4] = 0;   // header type 0, single function
  unsigned found = 0;
  pci::enumerate(e, [&](pci::device<pci::ecam_access>& d) {
    ++found;
    CHECK(d.addr() == pci::address{0, 1, 0});
    CHECK_EQ(d.vendor(), 0x1af4u);
  });
  CHECK_EQ(found, 1u);
}

TEST_CASE("pci: enumeration, BAR sizing and MSI-X capability") {
  static fake_config c{};
  auto& nic = c.fns[0][3][0];
  nic.present = true;
  nic.cfg[0] = 0x10411af4;          // virtio-net, modern
  nic.cfg[1] = (1u << 20) | 0x0002; // status: capability list; command: memory
  nic.cfg[2] = 0x02000001;          // class 02 (network)
  nic.cfg[4] = 0xfebd1000;          // BAR0: 32-bit memory, 4 KiB
  nic.bar_size[0] = 0x1000;
  nic.cfg[8] = 0x0000000c; // BAR4: 64-bit prefetchable memory, 16 KiB
  nic.cfg[9] = 0x00000080; // upper half: base 0x80_0000_0000
  nic.bar_size[4] = 0x4000;
  nic.cfg[0x34 / 4] = 0x40;
  nic.cfg[0x40 / 4] = (0x50u << 8) | 0x09;                // vendor cap -> 0x50
  nic.cfg[0x50 / 4] = (0x0002u << 16) | (0u << 8) | 0x11; // MSI-X, 3 entries, end of list
  nic.cfg[0x54 / 4] = 0x00002004;                         // table: BAR4 + 0x2000
  nic.cfg[0x58 / 4] = 0x00003004;                         // PBA: BAR4 + 0x3000

  auto& bridge = c.fns[0][1][0];
  bridge.present = true;
  bridge.cfg[0] = 0x00018086;
  bridge.cfg[3] = 0x00010000; // header type 1
  bridge.cfg[6] = 0x00000100; // secondary bus 1
  auto& behind = c.fns[1][0][0];
  behind.present = true;
  behind.cfg[0] = 0x10421af4;

  int count = 0;
  bool saw_behind = false;
  pci::enumerate(c, [&](pci::device<fake_config>& d) {
    ++count;
    saw_behind |= d.addr() == pci::address{1, 0, 0};
  });
  CHECK_EQ(count, 3);
  CHECK(saw_behind);

  pci::device<fake_config> d(c, {0, 3, 0});
  CHECK_EQ(d.vendor(), 0x1af4);
  CHECK_EQ(d.device_id(), 0x1041);
  CHECK_EQ(d.class_code(), 2);
  auto b0 = d.read_bar(0);
  CHECK(b0.memory && !b0.is64);
  CHECK_EQ(b0.base.value, 0xfebd1000u);
  CHECK_EQ(b0.size, 0x1000u);
  auto b4 = d.read_bar(4);
  CHECK(b4.is64 && b4.prefetchable);
  CHECK_EQ(b4.base.value, 0x8000000000ull);
  CHECK_EQ(b4.size, 0x4000u);
  CHECK_EQ(nic.cfg[1] & 0xffff, 0x0002u); // command restored after sizing
  CHECK_EQ(d.find_capability(pci::cap::vendor), 0x40);
  pci::msix_info m;
  REQUIRE(d.read_msix(m));
  CHECK_EQ(m.table_size, 3);
  CHECK_EQ(m.table_bar, 4);
  CHECK_EQ(m.table_offset, 0x2000u);
  d.enable_msix(m, true);
  CHECK(d.read16(m.cap_offset + 2) & 0x8000);
  d.set_command(pci::cmd::bus_master);
  CHECK_EQ(nic.cfg[1] & 0xffff, 0x0406u); // MSI-X enable set INTx Disable
  CHECK_EQ(nic.cfg[1] >> 16, 1u << 4);    // status bits not cleared by command writes

  std::uint32_t table[12]{};
  pci::write_msix_entry(table, 1, 0xfee00000, 48);
  CHECK_EQ(table[4], 0xfee00000u);
  CHECK_EQ(table[6], 48u);
  CHECK_EQ(table[7], 0u);
}

TEST_CASE("pci: the scan passes over a vendor ID of zero and one that says retry") {
  static fake_config c{};
  const std::uint32_t ids[] = {0x10410000u, 0xffff0001u, 0x10411af4u}; // zero, retry, present
  for (unsigned i = 0; i < 3; ++i) {
    c.fns[0][i][0].present = true;
    c.fns[0][i][0].cfg[0] = ids[i];
  }
  c.fns[0][2][0].cfg[3] = 0x00800000; // multifunction: function 3 is not ready either
  c.fns[0][2][3].present = true;
  c.fns[0][2][3].cfg[0] = 0xffff0001u;
  // Function 0 not ready: the device's others are not asked, though one would answer.
  c.fns[0][3][0].present = true;
  c.fns[0][3][0].cfg[0] = 0xffff0001u;
  c.fns[0][3][0].cfg[3] = 0x00800000;
  c.fns[0][3][1].present = true;
  c.fns[0][3][1].cfg[0] = 0x10411af4u;
  unsigned found = 0;
  pci::enumerate(c, [&](pci::device<fake_config>& d) {
    ++found;
    CHECK(d.addr() == pci::address{0, 2, 0});
  });
  CHECK_EQ(found, 1u);
}

TEST_CASE("pci: a bus that two bridges name is scanned once") {
  static fake_config c{};
  for (int d : {1, 2}) { // two bridges, both claiming bus 1
    auto& br = c.fns[0][d][0];
    br.present = true;
    br.cfg[0] = 0x00018086;
    br.cfg[3] = 0x00010000; // header type 1 (bridge)
    br.cfg[6] = 0x00000100; // secondary bus 1
  }
  auto& leaf = c.fns[1][0][0];
  leaf.present = true;
  leaf.cfg[0] = 0x10411af4;
  int leaf_visits = 0, total = 0;
  pci::enumerate(c, [&](pci::device<fake_config>& d) {
    ++total;
    leaf_visits += d.addr().bus == 1 ? 1 : 0;
  });
  CHECK_EQ(leaf_visits, 1);
  CHECK_EQ(total, 3);
}

TEST_CASE("pci: a host bridge reaches a BAR range only through one of its windows") {
  using vtr::bus_addr, vtr::phys_addr;
  pci::host_bridge b;
  CHECK(!b.to_phys(bus_addr{0x1000'0000}, 0x1000).has_value()); // no windows: nothing
  // A 32-bit window at bus 0x1000_0000 seen by the CPU at 0x3_1000_0000, and a 64-bit
  // window mapped one to one.
  CHECK(b.add({bus_addr{0x1000'0000}, phys_addr{0x3'1000'0000}, 0x2eff'0000}));
  CHECK(b.add({bus_addr{0x80'0000'0000}, phys_addr{0x80'0000'0000}, 0x80'0000'0000}));
  CHECK(!b.add({})); // empty: refused
  CHECK_EQ(b.windows(), 2u);
  CHECK(b.to_phys(bus_addr{0x1000'4000}, 0x1000) == phys_addr{0x3'1000'4000});
  CHECK(b.to_phys(bus_addr{0x80'0000'4000}, 0x4000) == phys_addr{0x80'0000'4000});
  CHECK(!b.to_phys(bus_addr{0x0fff'f000}, 0x1000).has_value());                // below the first
  CHECK(b.to_phys(bus_addr{0x3efe'f000}, 0x1000) == phys_addr{0x3'3efe'f000}); // its last page
  CHECK(!b.to_phys(bus_addr{0x3efe'f000}, 0x2000).has_value());                // runs out of it
  // Full: the fifth window is refused and changes nothing.
  CHECK(b.add({bus_addr{0}, phys_addr{0}, 1}));
  CHECK(b.add({bus_addr{2}, phys_addr{2}, 1}));
  CHECK(!b.add({bus_addr{4}, phys_addr{4}, 1}));
  CHECK_EQ(b.windows(), pci::host_bridge::max_windows);
  CHECK(!b.to_phys(bus_addr{4}, 1).has_value());
  // The identity bridge of a PC.
  CHECK(pci::host_bridge::identity().to_phys(bus_addr{0xfebd'1000}, 0x1000) ==
        phys_addr{0xfebd'1000});
}
