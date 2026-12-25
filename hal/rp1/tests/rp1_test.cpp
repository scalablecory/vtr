// The RP1 endpoint layer against the simulated RP1 (vtr/rp1/testing/rp1_model.hpp) behind a
// root port on the simulated PCIe bus: identification and its refusals, BAR mapping, start
// and stop, claims, 2.4's aliases, MSI-X routing with IACK (RP1 Peripherals 6.2), polling
// without interrupts, a dropped link and whole-chip reset recovery. The clocks are in
// rp1_clocks_test.cpp.
#include "fixture.hpp"

#include <vtr/pci/pcie.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace rp1_tests;
using rp1::block_id;
using rp1::error;

TEST_CASE("rp1: each error has a text of its own") {
  CHECK_EQ(testing::error_text_fault(error::not_rp1, error::timeout), "");
}

namespace {

// A block model with one read-write register at 0x10 (and 0x4), for the windows' tests.
struct scratch_block {
  rp1::testing::sim_block<4> block;
  scratch_block() {
    (void)block.space.add(0x4, 4, regs::access::rw);
    (void)block.space.add(0x10, 4, regs::access::rw);
  }
};

} // namespace

// --- identification ------------------------------------------------------------------------

TEST_CASE("rp1: a C0 whose firmware has run is identified, with its BARs and MSI-X table") {
  fixture f;
  REQUIRE(f.assigned.complete());
  const auto id = rp1::identify(f.dev);
  REQUIRE(id.has_value());
  CHECK_EQ(id->bars[1].size, model::bar1_bytes);
  CHECK_EQ(id->bars[2].size, rp1::sram_bytes);
  CHECK_EQ(id->bars[1].base.value, 0u); // the largest BAR first, at the aperture's start
  CHECK(id->msix_usable);
  CHECK_EQ(id->msix.table_size, 64u);
  CHECK_EQ(id->msix.table_bar, 0u);
}

TEST_CASE("rp1: another vendor or device is not an RP1, and another revision is unsupported") {
  fixture vendor(model::options{.vendor = 0x14e4});
  CHECK(rp1::identify(vendor.dev).error_or(no_error) == error::not_rp1);
  fixture device(model::options{.device = 0x0002});
  CHECK(rp1::identify(device.dev).error_or(no_error) == error::not_rp1);
  fixture b0(model::options{.revision = 1});
  CHECK(rp1::identify(b0.dev).error_or(no_error) == error::unsupported);
}

TEST_CASE("rp1: a BAR1 of 64 KiB means RP1's firmware has not run") {
  fixture f(model::options{.firmware_ran = false});
  CHECK(rp1::identify(f.dev).error_or(no_error) == error::firmware_not_running);
}

TEST_CASE("rp1: an MSI-X table that does not fit its BAR is not usable") {
  fixture f;
  const auto id = rp1::identify(f.dev);
  REQUIRE(id.has_value());
  // Table Offset/BIR: past BAR0's 16 KiB.
  f.cfg.set32(f.rp1.function(), id->msix.cap_offset + 4u, 0x4000);
  const auto moved = rp1::identify(f.dev);
  REQUIRE(moved.has_value());
  CHECK(!moved->msix_usable);
  f.cfg.set32(f.rp1.function(), id->msix.cap_offset + 4u, 3); // BIR 3: no such BAR
  CHECK(!rp1::identify(f.dev)->msix_usable);
}

TEST_CASE("rp1: a function that reads all ones is gone") {
  fixture f;
  f.rp1.link_down();
  CHECK(rp1::identify(f.dev).error_or(no_error) == error::device_gone);
}

TEST_CASE("rp1: a BAR1 or BAR2 the function does not implement is unassigned") {
  fixture f;
  f.cfg.wmask32(f.rp1.function(), pci::reg::bar0 + 8, 0); // BAR2 hardwired to zero
  f.cfg.set32(f.rp1.function(), pci::reg::bar0 + 8, 0);
  CHECK(rp1::identify(f.dev).error_or(no_error) == error::bar_unassigned);
}

// --- mapping -------------------------------------------------------------------------------

namespace {
// The Pi 5's pcie2 outbound window: bus 0 for 64 MiB at CPU 0x1f_0000_0000.
pci::host_bridge pi5_bridge() {
  pci::host_bridge b;
  (void)b.add({bus_addr{0}, phys_addr{0x1f'0000'0000ull}, 0x400'0000});
  return b;
}
struct recording_mapper {
  unsigned calls = 0, refuse_call = 0; // refuse_call: the n-th call (1-based) returns nullptr
  std::uint64_t phys[4]{}, size[4]{};
  volatile void* operator()(phys_addr p, std::uint64_t n) {
    phys[calls % 4] = p.value;
    size[calls % 4] = n;
    ++calls;
    static std::byte fake[16];
    return calls == refuse_call ? nullptr : fake;
  }
};
} // namespace

TEST_CASE("rp1: map_bars maps BAR1, BAR2 and the MSI-X table through the host bridge") {
  fixture f;
  const auto id = rp1::identify(f.dev);
  REQUIRE(id.has_value());
  recording_mapper m;
  const auto w = rp1::map_bars(*id, pi5_bridge(), m);
  REQUIRE(w.has_value());
  CHECK_EQ(m.calls, 3u);
  CHECK_EQ(m.phys[0], 0x1f'0000'0000ull + id->bars[1].base.value);
  CHECK_EQ(m.size[0], model::bar1_bytes);
  CHECK_EQ(m.phys[1], 0x1f'0000'0000ull + id->bars[2].base.value);
  CHECK_EQ(m.size[1], rp1::sram_bytes);
  CHECK_EQ(m.phys[2], 0x1f'0000'0000ull + id->bars[0].base.value);
  CHECK_EQ(m.size[2], 64u * 16);
  CHECK_EQ(w->peripheral_bytes, model::bar1_bytes);
  CHECK_EQ(w->msix_entries, 64u);
}

TEST_CASE("rp1: map_bars refuses an unassigned or unreachable BAR and a mapper's refusal") {
  fixture f;
  const auto id = rp1::identify(f.dev);
  REQUIRE(id.has_value());
  rp1::function_info misaligned = *id;
  misaligned.bars[1].base = bus_addr{0x1000};
  recording_mapper m;
  CHECK(rp1::map_bars(misaligned, pi5_bridge(), m).error_or(no_error) == error::bar_unassigned);
  rp1::function_info absent = *id;
  absent.bars[2] = {};
  CHECK(rp1::map_bars(absent, pi5_bridge(), m).error_or(no_error) == error::bar_unassigned);
  pci::host_bridge narrow;
  (void)narrow.add({bus_addr{0x800'0000}, phys_addr{0x1f'0000'0000ull}, 0x100'0000});
  CHECK(rp1::map_bars(*id, narrow, m).error_or(no_error) == error::bar_unassigned);
  recording_mapper refuses{.refuse_call = 1};
  CHECK(rp1::map_bars(*id, pi5_bridge(), refuses).error_or(no_error) == error::map_failed);
  recording_mapper refuses_sram{.refuse_call = 2};
  CHECK(rp1::map_bars(*id, pi5_bridge(), refuses_sram).error_or(no_error) == error::map_failed);
}

TEST_CASE("rp1: a table the mapper refuses, or no usable MSI-X, leaves the chip polled") {
  fixture f;
  const auto id = rp1::identify(f.dev);
  REQUIRE(id.has_value());
  recording_mapper table_refused{.refuse_call = 3};
  const auto w = rp1::map_bars(*id, pi5_bridge(), table_refused);
  REQUIRE(w.has_value());
  CHECK_EQ(w->msix_entries, 0u);
  rp1::function_info unusable = *id;
  unusable.msix_usable = false;
  recording_mapper m;
  CHECK_EQ(rp1::map_bars(unusable, pi5_bridge(), m)->msix_entries, 0u);
  CHECK_EQ(m.calls, 2u);
}

// --- start and stop --------------------------------------------------------------------------

TEST_CASE("rp1: start turns on decoding and mastering, masks every vector and enables MSI-X") {
  fixture f;
  // What a previous owner (firmware, an earlier boot stage) may have left enabled.
  f.rp1.pcie().write(rp1::pcie_cfg::msix_cfg(5), rp1::pcie_cfg::enable);
  f.rp1.pcie().write(rp1::pcie_cfg::msix_cfg(63), rp1::pcie_cfg::enable);
  auto table = f.rp1.windows().msix_table;
  f.cfg.set32(f.rp1.function(), pci::reg::command,
              f.cfg.get32(f.rp1.function(), pci::reg::command) | pci::cmd::memory);
  table.write<std::uint32_t>(5 * 16 + 12, 0);
  table.write<std::uint32_t>(63 * 16 + 12, 0);
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  CHECK(c.started());
  const std::uint32_t cmd = f.cfg.get32(f.rp1.function(), pci::reg::command);
  CHECK((cmd & pci::cmd::memory) != 0);
  CHECK((cmd & pci::cmd::bus_master) != 0);
  CHECK((cmd & pci::cmd::intx_disable) != 0);
  for (unsigned v = 0; v < 64; ++v) {
    CHECK_EQ(f.rp1.pcie().cfg(v), 0u);
    CHECK_EQ(f.rp1.table(v, 3), 1u);
  }
  const auto id = rp1::identify(f.dev);
  const std::uint32_t ctl = f.cfg.get32(f.rp1.function(), id->msix.cap_offset) >> 16;
  CHECK((ctl & 0x8000) != 0);
  CHECK((ctl & 0x4000) == 0);
  CHECK_EQ(c.msix_entries(), 64u);
  CHECK_EQ(f.rp1.decode_off, 0u);
}

TEST_CASE("rp1: start refuses a B0 or another CHIP_ID, and one reading all ones is gone") {
  fixture b0(model::options{.chip_id = rp1::chip_id_b0});
  chip c;
  CHECK(b0.bring_up(c).error_or(no_error) == error::unsupported);
  CHECK(!c.started());
  fixture other(model::options{.chip_id = 0x12345678});
  CHECK(other.bring_up(c).error_or(no_error) == error::unsupported);
  fixture gone;
  const auto id = rp1::identify(gone.dev);
  REQUIRE(id.has_value());
  gone.rp1.link_down();
  CHECK(c.start(gone.dev, *id, gone.rp1.windows()).error_or(no_error) == error::device_gone);
  CHECK(!c.started());
}

TEST_CASE("rp1: start refuses a clock table without the crystal's or clk_sys's rate") {
  fixture f;
  const auto id = rp1::identify(f.dev);
  REQUIRE(id.has_value());
  chip c;
  rp1::chip_config no_sys;
  no_sys.clock_hz[static_cast<unsigned>(rp1::clock_id::sys)] = 0;
  CHECK(!no_sys.valid());
  CHECK(c.start(f.dev, *id, f.rp1.windows(), no_sys).error_or(no_error) == error::invalid_argument);
  rp1::chip_config no_xosc;
  no_xosc.clock_hz[static_cast<unsigned>(rp1::clock_id::xosc)] = 0;
  CHECK(!no_xosc.valid());
  CHECK(rp1::chip_config{}.valid());
  CHECK(!c.started());
  CHECK_EQ(f.cfg.get32(f.rp1.function(), pci::reg::command) & pci::cmd::memory, 0u);
}

TEST_CASE("rp1: start twice is busy and changes nothing") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto i2c = c.claim(block_id::i2c0);
  REQUIRE(i2c.has_value());
  CHECK(f.bring_up(c).error_or(no_error) == error::busy);
  CHECK(c.claimed(block_id::i2c0));
}

TEST_CASE("rp1: stop is refused while a block is claimed; then masks every vector and MSI-X") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  msi_lines lines;
  {
    auto i2c = c.claim(block_id::i2c0);
    REQUIRE(i2c.has_value());
    REQUIRE(i2c->route(0, lines, 3).has_value());
    CHECK(c.stop(f.dev).error_or(no_error) == error::busy);
  }
  REQUIRE(c.stop(f.dev).has_value());
  CHECK(!c.started());
  CHECK_EQ(f.rp1.pcie().cfg(7), 0u);
  const auto id = rp1::identify(f.dev);
  CHECK((f.cfg.get32(f.rp1.function(), id->msix.cap_offset) >> 16 & 0x8000) == 0);
  CHECK(c.claim(block_id::i2c0).error_or(no_error) == error::not_started);
  CHECK(c.stop(f.dev).error_or(no_error) == error::not_started);
  CHECK(c.pending_sources().error_or(no_error) == error::not_started);
}

// --- claims and windows ----------------------------------------------------------------------

TEST_CASE("rp1: a block is claimed once, at its Table 2 offset, and freed when destroyed") {
  fixture f;
  scratch_block i2c0;
  f.rp1.attach(block_id::i2c0, i2c0.block);
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  {
    auto p = c.claim(block_id::i2c0);
    REQUIRE(p.has_value());
    CHECK(c.claim(block_id::i2c0).error_or(no_error) == error::in_use);
    auto w = p->registers();
    w.write<std::uint32_t>(0x10, 0xabcd);
    CHECK_EQ(i2c0.block.space.peek(0x10), 0xabcdu);
    CHECK_EQ(p->system_address(), 0xc0'4007'0000ull);
    CHECK_EQ(p->sources(), 1u);
    auto moved = std::move(*p);
    CHECK(c.claimed(block_id::i2c0));
    CHECK_EQ(moved.id(), block_id::i2c0);
  }
  CHECK(!c.claimed(block_id::i2c0));
  CHECK(c.claim(block_id::i2c0).has_value());
  CHECK_EQ(f.rp1.unmodelled, 0u);
}

TEST_CASE("rp1: moving a claim onto another releases the one it held") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto a = c.claim(block_id::spi0);
  auto b = c.claim(block_id::spi1);
  REQUIRE(a.has_value());
  REQUIRE(b.has_value());
  *a = std::move(*b);
  CHECK(!c.claimed(block_id::spi0));
  CHECK(c.claimed(block_id::spi1));
  CHECK_EQ(a->id(), block_id::spi1);
}

TEST_CASE("rp1: an atomic block has the XOR, set and clear aliases; another has none") {
  fixture f;
  scratch_block bank;
  f.rp1.attach(block_id::io_bank0, bank.block);
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto p = c.claim(block_id::io_bank0);
  REQUIRE(p.has_value());
  p->registers().write<std::uint32_t>(0x4, 0b1100);
  p->atomic(rp1::alias::set_bits)->write<std::uint32_t>(0x4, 0b0001);
  CHECK_EQ(bank.block.space.peek(0x4), 0b1101u);
  p->atomic(rp1::alias::clear_bits)->write<std::uint32_t>(0x4, 0b0100);
  CHECK_EQ(bank.block.space.peek(0x4), 0b1001u);
  p->atomic(rp1::alias::xor_bits)->write<std::uint32_t>(0x4, 0b0011);
  CHECK_EQ(bank.block.space.peek(0x4), 0b1010u);
  CHECK_EQ(p->atomic(rp1::alias::xor_bits)->read<std::uint32_t>(0x4), 0b1010u);
  auto i2c = c.claim(block_id::i2c1);
  REQUIRE(i2c.has_value());
  CHECK(!i2c->atomic(rp1::alias::set_bits).has_value());
}

TEST_CASE("rp1: a block past BAR1's end cannot be claimed") {
  fixture f;
  chip c;
  const auto id = rp1::identify(f.dev);
  auto w = f.rp1.windows();
  w.peripheral_bytes = 0x20'0000; // 2 MiB: the USB hosts lie beyond
  REQUIRE(c.start(f.dev, *id, w).has_value());
  CHECK(c.claim(block_id::usbhost0).error_or(no_error) == error::bar_unassigned);
  CHECK(c.claim(block_id::dma).has_value());
}

TEST_CASE("rp1: the SRAM is a claim of its own, in BAR2") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto sram = c.claim(block_id::shared_sram);
  REQUIRE(sram.has_value());
  sram->registers().write<std::uint32_t>(0xff00, 0x4f495020);
  CHECK_EQ(f.rp1.sram()[0xff00], 0x20u);
  CHECK_EQ(sram->system_address(), 0xc0'2000'ff00ull - 0xff00);
  CHECK_EQ(sram->clock_hz(), 0u);
  CHECK(c.claim(block_id::shared_sram).error_or(no_error) == error::in_use);
}

// --- interrupts ------------------------------------------------------------------------------

TEST_CASE("rp1: a routed level source sends one MSI with the line's message until acknowledged") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto i2c = c.claim(block_id::i2c0); // source 7
  REQUIRE(i2c.has_value());
  msi_lines lines;
  REQUIRE(i2c->route(0, lines, 5).has_value());
  CHECK_EQ(*i2c->line(0), 5u);
  CHECK_EQ(f.rp1.pcie().cfg(7), rp1::pcie_cfg::enable | rp1::pcie_cfg::iack_en);
  CHECK_EQ(f.rp1.msi_count(), 0u);
  f.rp1.set_source(7, true);
  REQUIRE(f.rp1.msi_count() == 1);
  CHECK_EQ(f.rp1.msis()[0].vector, 7u);
  CHECK_EQ(f.rp1.msis()[0].address, msi_lines::doorbell);
  CHECK_EQ(f.rp1.msis()[0].data, 0x65u);
  CHECK(*i2c->pending(0));
  // The driver drains the block (the source drops), then acknowledges: nothing more.
  f.rp1.set_source(7, false);
  i2c->acknowledge(0);
  CHECK_EQ(f.rp1.msi_count(), 1u);
  CHECK(!f.rp1.pcie().iack_masked(7));
  f.rp1.set_source(7, true);
  CHECK_EQ(f.rp1.msi_count(), 2u);
}

TEST_CASE("rp1: an event during the handler sends a new MSI at the acknowledge") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto uart = c.claim(block_id::uart0); // source 25
  REQUIRE(uart.has_value());
  msi_lines lines;
  REQUIRE(uart->route(0, lines, 9).has_value());
  f.rp1.set_source(25, true);
  CHECK_EQ(f.rp1.msis_for(25), 1u);
  // Still high when the handler acknowledges (a second event came in): IACK re-sends.
  uart->acknowledge(0);
  CHECK_EQ(f.rp1.msis_for(25), 2u);
  f.rp1.set_source(25, false);
  uart->acknowledge(0);
  CHECK_EQ(f.rp1.msis_for(25), 2u);
}

TEST_CASE("rp1: an IACK that overtakes the block's clear gives a spurious MSI, then nothing") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto spi = c.claim(block_id::spi0); // source 19
  REQUIRE(spi.has_value());
  msi_lines lines;
  REQUIRE(spi->route(0, lines, 2).has_value());
  f.rp1.set_source(19, true);
  spi->acknowledge(0); // arrives before the block's clear
  CHECK_EQ(f.rp1.msis_for(19), 2u);
  f.rp1.set_source(19, false); // the clear lands
  CHECK(!*spi->pending(0));    // the spurious MSI's handler finds nothing
  spi->acknowledge(0);
  CHECK_EQ(f.rp1.msis_for(19), 2u);
}

TEST_CASE("rp1: acknowledging an already-serviced vector sends nothing") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto pwm = c.claim(block_id::pwm0); // source 5
  REQUIRE(pwm.has_value());
  msi_lines lines;
  REQUIRE(pwm->route(0, lines, 1).has_value());
  pwm->acknowledge(0);
  pwm->acknowledge(0);
  CHECK_EQ(f.rp1.msi_count(), 0u);
}

TEST_CASE("rp1: a source already high when routed sends its MSI then") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  f.rp1.set_source(0, true); // io_bank0
  auto gpio = c.claim(block_id::io_bank0);
  REQUIRE(gpio.has_value());
  msi_lines lines;
  REQUIRE(gpio->route(0, lines, 4).has_value());
  CHECK_EQ(f.rp1.msis_for(0), 1u);
}

TEST_CASE("rp1: an edge source runs without IACK_EN and sends an MSI on every pulse") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto usb = c.claim(block_id::usbhost1); // sources 35 to 39
  REQUIRE(usb.has_value());
  CHECK_EQ(usb->sources(), 5u);
  msi_lines lines;
  REQUIRE(usb->route(2, lines, 8).has_value());
  CHECK_EQ(f.rp1.pcie().cfg(37), rp1::pcie_cfg::enable);
  f.rp1.pulse_source(37);
  f.rp1.pulse_source(37);
  CHECK_EQ(f.rp1.msis_for(37), 2u);
  usb->acknowledge(2); // no IACK for an edge: nothing written
  CHECK_EQ(f.rp1.pcie().cfg(37), rp1::pcie_cfg::enable);
}

TEST_CASE(
    "rp1: routing refuses a source past the block's, a line past the platform's, no message") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto i2c = c.claim(block_id::i2c2);
  REQUIRE(i2c.has_value());
  msi_lines lines{.count = 4};
  CHECK(i2c->route(1, lines, 0).error_or(no_error) == error::invalid_argument);
  CHECK(i2c->route(0, lines, 4).error_or(no_error) == error::no_vector);
  msi_lines empty{.empty = true};
  CHECK(i2c->route(0, empty, 0).error_or(no_error) == error::no_msi);
  CHECK(!i2c->line(0).has_value());
  CHECK(i2c->pending(1).error_or(no_error) == error::invalid_argument);
  auto sysinfo = c.claim(block_id::sysinfo);
  REQUIRE(sysinfo.has_value());
  CHECK(sysinfo->route(0, lines, 0).error_or(no_error) == error::invalid_argument);
  f.rp1.set_source(9, true);
  CHECK_EQ(f.rp1.msi_count(), 0u);
}

TEST_CASE("rp1: a table with fewer entries than a source's vector refuses that route") {
  fixture f(model::options{.msix_entries = 8});
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  msi_lines lines;
  auto i2c0 = c.claim(block_id::i2c0); // vector 7: the table's last
  auto i2c1 = c.claim(block_id::i2c1); // vector 8: past it
  REQUIRE(i2c0.has_value());
  REQUIRE(i2c1.has_value());
  CHECK(i2c0->route(0, lines, 0).has_value());
  CHECK(i2c1->route(0, lines, 1).error_or(no_error) == error::no_vector);
}

TEST_CASE("rp1: without MSI-X the chip runs polled: routes are refused and pending is read") {
  fixture f(model::options{.msix = false});
  const auto id = rp1::identify(f.dev);
  REQUIRE(id.has_value());
  CHECK(!id->msix_usable);
  chip c;
  REQUIRE(c.start(f.dev, *id, f.rp1.windows()).has_value());
  auto i2c = c.claim(block_id::i2c3); // source 10
  REQUIRE(i2c.has_value());
  msi_lines lines;
  CHECK(i2c->route(0, lines, 0).error_or(no_error) == error::no_msi);
  CHECK(!*i2c->pending(0));
  f.rp1.set_source(10, true);
  CHECK(*i2c->pending(0));
  CHECK_EQ(*c.pending_sources(), std::uint64_t{1} << 10);
  CHECK(c.stop(f.dev).error_or(no_error) == error::busy);
}

TEST_CASE("rp1: start uses no more of the table than identify found usable") {
  fixture f;
  auto id = rp1::identify(f.dev);
  REQUIRE(id.has_value());
  id->msix_usable = false; // windows that offer a table the capability did not
  chip polled;
  REQUIRE(polled.start(f.dev, *id, f.rp1.windows()).has_value());
  CHECK_EQ(polled.msix_entries(), 0u);
  auto i2c = polled.claim(block_id::i2c0);
  REQUIRE(i2c.has_value());
  msi_lines lines;
  CHECK(i2c->route(0, lines, 0).error_or(no_error) == error::no_msi);
  i2c = polled.claim(block_id::i2c1).value(); // move-assigning releases I²C0
  CHECK(polled.claimed(block_id::i2c1));
  CHECK(!polled.claimed(block_id::i2c0));
}

TEST_CASE("rp1: start clamps the table's entries to the capability's size") {
  fixture f;
  auto id = rp1::identify(f.dev);
  REQUIRE(id.has_value());
  id->msix.table_size = 8;
  chip c;
  REQUIRE(c.start(f.dev, *id, f.rp1.windows()).has_value());
  CHECK_EQ(c.msix_entries(), 8u);
  auto i2c1 = c.claim(block_id::i2c1); // vector 8
  REQUIRE(i2c1.has_value());
  msi_lines lines;
  CHECK(i2c1->route(0, lines, 0).error_or(no_error) == error::no_vector);
}

TEST_CASE("rp1: an unrouted source sends nothing; the sub-driver's bounded poll sees it") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto adc = c.claim(block_id::adc); // source 52
  REQUIRE(adc.has_value());
  f.rp1.set_source(52, true);
  CHECK_EQ(f.rp1.msi_count(), 0u);
  CHECK(*adc->pending(0));
  CHECK_EQ(*c.pending_sources(), std::uint64_t{1} << 52);
}

TEST_CASE("rp1: unrouting or destroying a peripheral masks its vectors") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  msi_lines lines;
  {
    auto timer = c.claim(block_id::timer); // sources 26 to 29
    REQUIRE(timer.has_value());
    REQUIRE(timer->route(0, lines, 1).has_value());
    REQUIRE(timer->route(3, lines, 1).has_value());
    timer->unroute(0);
    CHECK_EQ(f.rp1.pcie().cfg(26), 0u);
    CHECK_EQ(f.rp1.table(26, 3), 1u);
    CHECK(!timer->line(0).has_value());
    CHECK_EQ(f.rp1.table(29, 3), 0u);
  }
  CHECK_EQ(f.rp1.pcie().cfg(29), 0u);
  CHECK_EQ(f.rp1.table(29, 3), 1u);
  f.rp1.set_source(29, true);
  CHECK_EQ(f.rp1.msi_count(), 0u);
}

TEST_CASE("rp1: routing a routed source again moves it to the new line") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto dma = c.claim(block_id::dma); // source 40
  REQUIRE(dma.has_value());
  msi_lines lines;
  REQUIRE(dma->route(0, lines, 1).has_value());
  REQUIRE(dma->route(0, lines, 11).has_value());
  CHECK_EQ(*dma->line(0), 11u);
  f.rp1.set_source(40, true);
  REQUIRE(f.rp1.msi_count() == 1);
  CHECK_EQ(f.rp1.msis()[0].data, 0x60u + 11);
}

TEST_CASE("rp1: a dropped link reads as device gone, and nothing waits on it") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  auto i2c = c.claim(block_id::i2c4);
  REQUIRE(i2c.has_value());
  f.rp1.link_down();
  CHECK(i2c->pending(0).error_or(no_error) == error::device_gone);
  CHECK(c.pending_sources().error_or(no_error) == error::device_gone);
  const unsigned before = f.rp1.gone_accesses;
  (void)i2c->pending(0);
  CHECK(f.rp1.gone_accesses - before <= 2u); // two reads, no retry loop
}

// --- whole-chip reset ------------------------------------------------------------------------

TEST_CASE("rp1: firmware_wait ends when BAR1 is resized, within its bound") {
  fixture f(model::options{.firmware_ran = false});
  rp1::firmware_wait<sim> w(f.dev, f.cfg.now);
  auto next = w.poll(f.cfg.now);
  REQUIRE(next.has_value());
  f.cfg.now = *next;
  // The firmware resizes BAR1 to 4 MiB.
  f.cfg.wmask32(f.rp1.function(), pci::reg::bar0 + 4,
                static_cast<std::uint32_t>(~(model::bar1_bytes - 1)) & 0xfffffff0u);
  next = w.poll(f.cfg.now);
  CHECK(!next.has_value());
  REQUIRE(w.outcome().has_value());
  CHECK(w.outcome()->has_value());
}

TEST_CASE("rp1: firmware_wait times out at its bound, or reports the function gone") {
  fixture f(model::options{.firmware_ran = false});
  const auto run = [&](rp1::firmware_wait<sim>& w) {
    unsigned polls = 0;
    while (const auto next = w.poll(f.cfg.now)) {
      f.cfg.now = *next;
      REQUIRE(++polls < 2000);
    }
    return polls;
  };
  rp1::firmware_wait<sim> slow(f.dev, f.cfg.now, {.bound_us = 50'000, .poll_us = 1'000});
  const std::uint64_t start = f.cfg.now;
  CHECK_EQ(run(slow), 50u);
  CHECK_EQ(f.cfg.now - start, 50'000u);
  CHECK(slow.outcome().value_or(still_waiting).error_or(no_error) == error::timeout);
  f.rp1.link_down();
  rp1::firmware_wait<sim> gone(f.dev, f.cfg.now, {.bound_us = 10'000, .poll_us = 1'000});
  (void)run(gone);
  CHECK(gone.outcome().value_or(still_waiting).error_or(no_error) == error::device_gone);
}

TEST_CASE("rp1: firmware_wait ends at once on a function that is not an RP1") {
  fixture f(model::options{.vendor = 0x1234, .firmware_ran = false});
  rp1::firmware_wait<sim> w(f.dev, f.cfg.now);
  CHECK(!w.poll(f.cfg.now).has_value());
  CHECK(w.outcome().value_or(still_waiting).error_or(no_error) == error::not_rp1);
}

TEST_CASE("rp1: a whole-chip reset is stop, secondary bus reset, firmware wait, assign, start") {
  fixture f;
  chip c;
  REQUIRE(f.bring_up(c).has_value());
  msi_lines lines;
  {
    auto i2c = c.claim(block_id::i2c0);
    REQUIRE(i2c.has_value());
    REQUIRE(i2c->route(0, lines, 5).has_value());
  }
  REQUIRE(c.stop(f.dev).has_value());
  const auto now = [&] { return f.cfg.now; };
  const auto sleep = [&](std::uint64_t us) { f.cfg.now += us == 0 ? 1 : us; };
  pci::device<sim> port(f.cfg, {0, 1, 0});
  CHECK_EQ(pci::reset_secondary_bus(port, now, sleep), pci::reset_state::done);
  REQUIRE(rp1::wait_for_firmware(f.dev, now, sleep).has_value());
  REQUIRE(pci::assign(f.cfg, fixture::resources(), f.topo).complete());
  REQUIRE(f.bring_up(c).has_value());
  auto i2c = c.claim(block_id::i2c0);
  REQUIRE(i2c.has_value());
  REQUIRE(i2c->route(0, lines, 5).has_value());
  f.rp1.clear_msis();
  f.rp1.set_source(7, false);
  f.rp1.set_source(7, true);
  CHECK_EQ(f.rp1.msis_for(7), 1u);
}
