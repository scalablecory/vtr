// Capabilities (standard and extended walks, MSI, MSI-X), the PCI Express capability's
// link state, error reporting and the secondary bus reset, over the simulated space.
#include <vtr/pci/pci.hpp>
#include <vtr/pci/pcie.hpp>
#include <vtr/pci/testing/sim_config.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using pci::testing::bar_kind;

namespace {
using sim = pci::testing::sim_config<8>;
constexpr std::size_t none = sim::none;

std::size_t endpoint(sim& s) {
  s.clear();
  return s.add(none, 1, 0, 0x8086, 0x10d3, 0x020000);
}

// A root port at 00:01.0 with bus 1 below it (numbered) and, unless `empty`, a function
// at 01:00.0 that answers with retries for `ready_us` after a reset.
struct port_and_device {
  std::size_t rp, dev;
};
port_and_device port(sim& s, bool empty = false, std::uint64_t ready_us = 0) {
  s.clear();
  port_and_device p{};
  p.rp = s.add(none, 1, 0, 0x1b36, 0x000c, 0x060400, 1);
  s.pcie(p.rp, pci::port_type::root_port);
  p.dev = none;
  if (!empty) {
    p.dev = s.add(p.rp, 0, 0, 0x8086, 0x10d3, 0x020000);
    s.bar(p.dev, 0, 0x1000, bar_kind::mem32);
    s.at(p.dev).ready_after_reset = ready_us;
  }
  s.snapshot();
  s.set32(p.rp, pci::reg::primary_bus, 0x00010100);
  return p;
}

// Drives a reset with a simulated clock; the number of polls it took.
struct reset_run {
  pci::reset_state state;
  unsigned polls = 0;
  std::uint64_t finished_at = 0;
};
reset_run run_reset(sim& s, pci::reset_timing t = {}) {
  pci::device<sim> bridge(s, {0, 1, 0});
  pci::secondary_reset<sim> r(bridge, s.now, t);
  reset_run out{};
  while (const auto next = r.poll(s.now)) {
    if (++out.polls > 100'000)
      break; // a stepper that never finishes fails here rather than hanging
    if (*next > s.now)
      s.now = *next;
  }
  out.state = r.state();
  out.finished_at = s.now;
  return out;
}
} // namespace

TEST_CASE("pci: the extended capability walk follows next pointers from 0x100") {
  static sim s;
  const auto i = endpoint(s);
  const auto a = s.ext_capability(i, 0x000d, 1, 8); // ACS
  const auto b = s.ext_capability(i, pci::ext_cap::aer, 2, 0x2c);
  const auto c = s.ext_capability(i, 0x000d, 1, 8); // a second one with the same ID
  pci::device<sim> d(s, {0, 1, 0});
  CHECK_EQ(d.find_ext_capability(pci::ext_cap::aer), b);
  CHECK_EQ(d.find_ext_capability(0x000d), a);
  CHECK_EQ(d.find_ext_capability(0x000d, a), c);
  CHECK_EQ(d.find_ext_capability(0x0019), 0); // not present
}

TEST_CASE("pci: the extended capability walk stops at a loop, a pointer below 0x100 or all ones") {
  static sim s;
  const auto i = endpoint(s);
  // 0x100 -> 0x100 forever: bounded.
  s.set32(i, 0x100, 0x1000'0000u | 0x000d);
  pci::device<sim> d(s, {0, 1, 0});
  s.reads = 0;
  CHECK_EQ(d.find_ext_capability(pci::ext_cap::aer), 0);
  CHECK(s.reads <= 961u);
  // A next pointer into the standard space ends the walk.
  s.set32(i, 0x100, 0x0400'0000u | 0x000d); // next 0x040
  s.set32(i, 0x040, pci::ext_cap::aer);     // which would read as the capability sought
  CHECK_EQ(d.find_ext_capability(pci::ext_cap::aer), 0);
  CHECK_EQ(d.find_ext_capability(pci::ext_cap::aer, 0x100), 0); // the same from `after`
  // No extended space (an access past 256 bytes reads all ones): none.
  s.set32(i, 0x100, 0xffffffffu);
  CHECK_EQ(d.find_ext_capability(0xffff), 0);
  // Offsets past 4 KiB read all ones and write nothing.
  CHECK_EQ(d.read32(4096 + 0x100), 0xffffffffu);
  s.writes = 0;
  d.write32(4096, 0);
  CHECK_EQ(s.writes, 0u);
}

TEST_CASE(
    "pci: a BAR whose mask has holes sizes as its lowest bit; a 64-bit BAR in slot 5 is 32-bit") {
  static sim s;
  const auto i = endpoint(s);
  s.wmask32(i, pci::reg::bar0, 0xf0f0'0000u); // holes: decodes as 1 MiB
  s.bar(i, 5, 0x1000, bar_kind::mem64);       // no slot for its upper half
  pci::device<sim> d(s, {0, 1, 0});
  CHECK_EQ(d.read_bar(0).size, 0x10'0000u);
  const auto b5 = d.read_bar(5);
  CHECK(!b5.is64);
  CHECK_EQ(b5.size, 0x1000u);
}

TEST_CASE("pci: MSI programs a 64-bit message, the vector count and unmasks; INTx goes off") {
  static sim s;
  const auto i = endpoint(s);
  const auto c = s.msi(i, true, true, 3); // 64-bit, per-vector masking, up to 8 vectors
  s.set32(i, c + 0x10u, 0xff);            // every vector masked
  pci::device<sim> d(s, {0, 1, 0});
  pci::msi_info m;
  REQUIRE(d.read_msi(m));
  CHECK(m.is64);
  CHECK(m.per_vector_mask);
  CHECK_EQ(m.max_log2, 3);
  CHECK(d.enable_msi(m, dma_addr{0x1'0800'0040}, 96, 2)); // four vectors from 96
  CHECK_EQ(s.get32(i, c + 4u), 0x0800'0040u);
  CHECK_EQ(s.get32(i, c + 8u), 0x1u);
  CHECK_EQ(s.get32(i, c + 0xcu) & 0xffff, 96u);
  CHECK_EQ(s.get32(i, c + 0x10u), 0u); // unmasked
  const std::uint16_t ctl = d.read16(c + 2u);
  CHECK(ctl & 1);
  CHECK_EQ((ctl >> 4) & 7, 2);
  CHECK(d.read16(pci::reg::command) & pci::cmd::intx_disable);
  CHECK(d.mask_msi(m, 1, true));
  CHECK_EQ(s.get32(i, c + 0x10u), 2u);
  d.disable_msi(m);
  CHECK_EQ(d.read16(c + 2u) & 1, 0);
}

TEST_CASE("pci: masking an MSI capability at the end of the list's space leaves the header") {
  static sim s;
  const auto i = endpoint(s);
  s.set32(i, pci::reg::command, std::uint32_t{pci::status::capability_list} << 16);
  s.set32(i, pci::reg::capabilities, 0xf4);
  s.set32(i, 0xf4, pci::cap::msi | (0x0180u << 16)); // 64-bit, per-vector masking
  pci::device<sim> d(s, {0, 1, 0});
  pci::msi_info m;
  REQUIRE(d.read_msi(m));
  CHECK_EQ(m.cap_offset, 0xf4);
  // Its mask register would be at 0x104: 0x04, the command register, in eight bits.
  CHECK(d.mask_msi(m, 0, true));
  CHECK_EQ(d.read16(pci::reg::command), 0);
}

TEST_CASE("pci: MSI refuses what the capability cannot carry, and changes nothing") {
  static sim s;
  const auto i = endpoint(s);
  const auto c = s.msi(i, false, false, 1); // 32-bit, no masking, up to 2 vectors
  pci::device<sim> d(s, {0, 1, 0});
  pci::msi_info m;
  REQUIRE(d.read_msi(m));
  CHECK(!d.enable_msi(m, dma_addr{0x1'0000'0000}, 64));    // above 4 GiB on a 32-bit one
  CHECK(!d.enable_msi(m, dma_addr{0x0800'0040}, 64, 2));   // four vectors: more than offered
  CHECK(!d.enable_msi(m, dma_addr{0x0800'0040}, 65, 1));   // data not aligned to two vectors
  CHECK(!d.enable_msi(m, dma_addr{0x0800'0042}, 64));      // address not dword aligned
  CHECK(!d.enable_msi(m, dma_addr{0x0800'0040}, 0x10000)); // data past 16 bits
  CHECK(!d.mask_msi(m, 0, true));
  CHECK_EQ(d.read16(c + 2u) & 1, 0);
  CHECK_EQ(s.get32(i, c + 4u), 0u);
  CHECK(d.enable_msi(m, dma_addr{0x0800'0040}, 64, 1));
  CHECK_EQ(s.get32(i, c + 8u) & 0xffff, 64u); // the data follows a 32-bit address
}

TEST_CASE("pci: MSI-X enable clears the function mask and disables INTx; the table must fit") {
  static sim s;
  const auto i = endpoint(s);
  s.bar(i, 3, 0x4000, bar_kind::mem32);
  const auto c = s.msix(i, 5, 3, 0x0, 3, 0x2000);
  s.set32(i, c, s.get32(i, c) | 0x4000u << 16); // function mask set
  pci::device<sim> d(s, {0, 1, 0});
  pci::msix_info m;
  REQUIRE(d.read_msix(m));
  CHECK(m.table_fits(d.read_bar(3)));
  CHECK(!m.table_fits(d.read_bar(0))); // absent
  pci::msix_info past = m;
  past.table_offset = 0x3ff0; // 5 entries of 16 bytes run past the 16 KiB BAR
  CHECK(!past.table_fits(d.read_bar(3)));
  d.enable_msix(m, true);
  CHECK_EQ(d.read16(c + 2u) & 0xc000, 0x8000);
  CHECK(d.read16(pci::reg::command) & pci::cmd::intx_disable);
}

TEST_CASE("pci: write16 does not write back the write-1-to-clear bits of the dword's other half") {
  static sim s;
  const auto i = endpoint(s);
  const auto c = s.pcie(i, pci::port_type::endpoint);
  s.set32(i, c + pci::pcie_reg::device_control, 0x000f'0000u); // four status bits set
  pci::device<sim> d(s, {0, 1, 0});
  REQUIRE(pci::enable_error_reporting(d));
  CHECK_EQ(d.read16(c + pci::pcie_reg::device_control) & 0xf, 0xf);
  CHECK_EQ(d.read16(c + pci::pcie_reg::device_status) & 0xf, 0xf); // still there to read
  // The command register never writes the status register's bits back.
  s.set32(i, pci::reg::command, std::uint32_t{pci::status::received_master_abort} << 16);
  d.set_command(pci::cmd::memory);
  CHECK(d.read16(pci::reg::status) & pci::status::received_master_abort);
}

TEST_CASE("pci: link state comes from the PCI Express capability; none without a link") {
  static sim s;
  auto p = port(s);
  pci::device<sim> rp(s, {0, 1, 0});
  const auto l = pci::read_link(rp);
  REQUIRE(l.has_value());
  CHECK_EQ(l->speed, 4);
  CHECK_EQ(l->width, 16);
  CHECK_EQ(l->max_speed, 4);
  CHECK(l->active_reporting);
  CHECK(l->active);
  CHECK_EQ(pci::speed_mtps(l->speed), 16000u);
  CHECK_EQ(pci::speed_mtps(9), 0u);
  s.fail(p.dev); // the device is gone: no link
  CHECK(!pci::read_link(rp)->active);
  const auto rcie = s.add(none, 2, 0, 0x1234, 1, 0x088000);
  s.pcie(rcie, pci::port_type::rc_endpoint);
  CHECK(!pci::read_link(pci::device<sim>(s, {0, 2, 0})).has_value());
  const auto plain = s.add(none, 3, 0, 0x1234, 1, 0x088000);
  (void)plain;
  CHECK(!pci::read_link(pci::device<sim>(s, {0, 3, 0})).has_value());
}

TEST_CASE(
    "pci: errors are read from status, device status and AER, and only what was read is cleared") {
  static sim s;
  const auto i = endpoint(s);
  const auto c = s.pcie(i, pci::port_type::endpoint);
  const auto a = s.aer(i);
  s.set32(i, pci::reg::command,
          s.get32(i, pci::reg::command) | std::uint32_t{pci::status::received_master_abort} << 16);
  s.set32(i, c + pci::pcie_reg::device_control, 0x0001'0000u);  // correctable detected
  s.set32(i, a + pci::aer_reg::correctable_status, 0x41u);      // receiver error, bad TLP
  s.set32(i, a + pci::aer_reg::uncorrectable_status, 1u << 12); // poisoned TLP
  s.set32(i, a + pci::aer_reg::uncorrectable_severity, 1u << 12);
  s.set32(i, a + pci::aer_reg::control, 12);
  s.set32(i, a + pci::aer_reg::header_log, 0x4a000001u);
  pci::device<sim> d(s, {0, 1, 0});
  const auto r = pci::read_errors(d);
  CHECK(r.any());
  CHECK_EQ(r.status, pci::status::received_master_abort);
  CHECK_EQ(r.device_status, 1);
  CHECK_EQ(r.aer, a);
  CHECK_EQ(r.correctable, 0x41u);
  CHECK_EQ(r.uncorrectable, 1u << 12);
  CHECK(r.fatal());
  CHECK_EQ(r.first_error, 12);
  CHECK_EQ(r.header[0], 0x4a000001u);
  CHECK(!r.root);
  // An error arriving between the read and the clear (bad DLLP) stays for the next read.
  s.set32(i, a + pci::aer_reg::correctable_status, 0x41u | 0x80u);
  pci::clear_errors(d, r);
  const auto after = pci::read_errors(d);
  CHECK_EQ(after.correctable, 0x80u);
  CHECK_EQ(after.uncorrectable, 0u);
  CHECK_EQ(after.status, 0);
  CHECK_EQ(after.device_status, 0);
}

TEST_CASE("pci: a root port's AER names the function an error message came from") {
  static sim s;
  auto p = port(s);
  const auto a = s.aer(p.rp, true);
  s.set32(p.rp, a + pci::aer_reg::root_status, 0x1u);  // ERR_COR received
  s.set32(p.rp, a + pci::aer_reg::source_id, 0x0100u); // from 01:00.0
  pci::device<sim> rp(s, {0, 1, 0});
  REQUIRE(pci::enable_error_reporting(rp));
  CHECK_EQ(s.get32(p.rp, a + pci::aer_reg::root_command), 7u);
  // The port forwards the messages from below (SERR# Enable), keeping the rest.
  CHECK_EQ(rp.read16(pci::reg::bridge_control) & pci::bridge_ctl::serr, pci::bridge_ctl::serr);
  CHECK(!(rp.read16(pci::reg::bridge_control) & pci::bridge_ctl::secondary_reset));
  s.pcie(p.dev, pci::port_type::endpoint);
  s.at(p.dev).wmask.fill(0xff); // a type 0 header's 0x3e (Max_Lat) would take a write
  pci::device<sim> ep(s, {1, 0, 0});
  REQUIRE(pci::enable_error_reporting(ep));
  CHECK_EQ(ep.read16(pci::reg::bridge_control), 0u); // and is not written
  const auto r = pci::read_errors(rp);
  CHECK(r.root);
  CHECK_EQ(r.root_status & 0x7f, 1u);
  CHECK(pci::source_address(r.correctable_source) == pci::address{1, 0, 0});
  pci::clear_errors(rp, r);
  CHECK_EQ(s.get32(p.rp, a + pci::aer_reg::root_status) & 0x7f, 0u);
  CHECK(!pci::read_errors(rp).any());
}

TEST_CASE("pci: error reporting on a root port without AER says that nothing will interrupt") {
  static sim s;
  const auto p = port(s);
  pci::device<sim> rp(s, {0, 1, 0});
  CHECK(!pci::enable_error_reporting(rp));
  // What can be on is on: the port forwards and records.
  CHECK_EQ(rp.read16(pci::reg::bridge_control) & pci::bridge_ctl::serr, pci::bridge_ctl::serr);
  CHECK_EQ(s.get32(p.rp, 0x40 + pci::pcie_reg::device_control) & 0xfu, 0xfu);
  // An endpoint without AER sends its messages all the same.
  s.pcie(p.dev, pci::port_type::endpoint);
  pci::device<sim> endpoint(s, {1, 0, 0});
  CHECK(pci::enable_error_reporting(endpoint));
}

TEST_CASE("pci reset: a root port's reset holds, waits for the link and 100 ms, then for retries") {
  static sim s;
  auto p = port(s, false, 300'000); // the device answers retries for 300 ms
  s.at(p.rp).link_after_reset = 50'000;
  s.now = 1'000'000;
  pci::device<sim> bridge(s, {0, 1, 0});
  pci::secondary_reset<sim> r(bridge, s.now);
  CHECK(r.state() == pci::reset_state::asserting);
  CHECK(bridge.read16(pci::reg::bridge_control) & pci::bridge_ctl::secondary_reset);
  CHECK(s.get32(p.rp, 0x40 + pci::pcie_reg::root_control) & (1u << 4)); // CRS visibility on
  // Held for at least 1 ms: not released at 1 ms less a microsecond.
  auto next = r.poll(s.now + 999);
  REQUIRE(next.has_value());
  CHECK(*next >= s.now + 1000);
  CHECK(bridge.read16(pci::reg::bridge_control) & pci::bridge_ctl::secondary_reset);
  s.now = *next;
  next = r.poll(s.now);
  CHECK(!(bridge.read16(pci::reg::bridge_control) & pci::bridge_ctl::secondary_reset));
  const std::uint64_t released = s.now;
  // The link comes back 50 ms later; the device is polled no sooner than 100 ms after.
  bool polled_early = false;
  while (next) {
    s.now = *next > s.now ? *next : s.now;
    const auto reads = s.reads;
    next = r.poll(s.now);
    if (s.now < released + 150'000 && r.state() == pci::reset_state::ready && s.reads > reads)
      polled_early = true;
  }
  CHECK(!polled_early);
  CHECK(r.state() == pci::reset_state::done);
  CHECK(s.now >= released + 300'000); // after the retries stopped
  CHECK(s.now < released + 300'000 + 2'000);
  CHECK_EQ(s.get32(p.rp, 0x40 + pci::pcie_reg::root_control) & (1u << 4), 0u); // restored
}

TEST_CASE("pci reset: a device that never stops retrying times out after the ready bound") {
  static sim s;
  auto p = port(s, false, ~std::uint64_t{0} / 2);
  const auto run = run_reset(s);
  CHECK(run.state == pci::reset_state::timed_out);
  CHECK(run.finished_at >= 2'000u + 100'000u + 1'000'000u);
  CHECK(run.finished_at <= 2'000u + 100'000u + 1'000'000u + 2'000u);
  CHECK(run.polls < 1'200u); // a poll a millisecond, not a spin
  (void)p;
}

TEST_CASE("pci reset: a device whose vendor reads zero is not ready, as the scans take it") {
  static sim s;
  const auto p = port(s);
  s.set32(p.dev, 0, 0);
  s.snapshot(); // the reset brings the zero back
  s.set32(p.rp, pci::reg::primary_bus, 0x00010100);
  CHECK(run_reset(s).state == pci::reset_state::timed_out);
}

TEST_CASE("pci reset: an empty root port reports no device after the settle time") {
  static sim s;
  port(s, true);
  const auto run = run_reset(s);
  CHECK(run.state == pci::reset_state::no_device);
  CHECK(run.finished_at < 200'000u);
}

TEST_CASE("pci reset: a link that does not come back is reported within the link bound") {
  static sim s;
  auto p = port(s);
  s.at(p.rp).link_after_reset = ~std::uint64_t{0} / 2;
  const auto run = run_reset(s);
  CHECK(run.state == pci::reset_state::link_down);
  CHECK(run.finished_at >= 1'002'000u);
  CHECK(run.finished_at <= 1'004'000u);
}

TEST_CASE("pci reset: a port without CRS visibility or link reporting still finishes, bounded") {
  static sim s;
  s.clear();
  const auto rp = s.add(none, 1, 0, 0x1b36, 0x000c, 0x060400, 1);
  s.pcie(rp, pci::port_type::root_port, 1, 1, false, false); // 2.5 GT/s, no reporting
  const auto dev = s.add(rp, 0, 0, 0x8086, 0x10d3, 0x020000);
  s.at(dev).ready_after_reset = 20'000;
  s.snapshot();
  s.set32(rp, pci::reg::primary_bus, 0x00010100);
  const auto run = run_reset(s);
  CHECK(run.state == pci::reset_state::done);
  CHECK(run.finished_at >= 102'000u); // 100 ms from the release, never sooner
  CHECK(run.finished_at <= 104'000u);
}

TEST_CASE("pci reset: below a conventional bridge the bus is ready after Trhfa, nothing polled") {
  static sim s;
  s.clear();
  const auto br = s.add(none, 1, 0, 0x1b36, 0x0001, 0x060400, 1);
  s.add(br, 3, 0, 0x1af4, 0x1000, 0x020000); // device 3: there is no device 0
  s.snapshot();
  s.set32(br, pci::reg::primary_bus, 0x00010100);
  const auto run = run_reset(s);
  CHECK(run.state == pci::reset_state::done);
  CHECK(run.finished_at >= 1'002'000u);
  CHECK(run.polls <= 3u);
}

TEST_CASE("pci reset: the blocking form sleeps through the same states") {
  static sim s;
  port(s, false, 5'000);
  pci::device<sim> bridge(s, {0, 1, 0});
  unsigned sleeps = 0;
  const auto st = pci::reset_secondary_bus(
      bridge, [&] { return s.now; },
      [&](std::uint64_t us) {
        ++sleeps;
        s.now += us ? us : 1;
      });
  CHECK(st == pci::reset_state::done);
  CHECK(sleeps < 20u);
}
