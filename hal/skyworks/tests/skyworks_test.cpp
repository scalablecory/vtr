// The Si534x driver against the Si5340 register model (testing/si5340_model.hpp) at 0x74,
// as on the HAT: bring-up in the device's order, the register list in pages and bursts,
// and phase-continuous frequency steps through N0's numerator.
#include <array>
#include <cmath>
#include <cstdint>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/skyworks/si534x.hpp>
#include <vtr/skyworks/testing/si5340_model.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
namespace sb = vtr::serial_bus;
namespace s = vtr::skyworks::si534x;
namespace m = vtr::skyworks::testing;

namespace {

using i2c_bus = sb::sim::i2c_controller<2>;
using i2c_dev = sb::i2c_device<i2c_bus>;
using driver = s::synth<i2c_dev, sb::sim::clock>;

struct rig {
  sb::sim::clock clock;
  i2c_bus bus;
  m::si5340_model hw{clock};
  i2c_dev dev{bus, s::i2c_address(0, 0)};
  driver syn{dev, clock};
  rig() { (void)bus.attach(0x74, hw); }
};

// A small frequency plan: registers on pages 1, 2 and 3, some consecutive.
constexpr std::array<s::reg_write, 9> plan{{{0x0102, 0x01},
                                            {0x0112, 0x06},
                                            {0x0113, 0x09},
                                            {0x0114, 0x3B},
                                            {0x0208, 0x02},
                                            {0x0209, 0x00},
                                            {0x02FF, 0x12},
                                            {0x0300, 0x34},
                                            {0x0A04, 0x00}}};

} // namespace

TEST_CASE("si534x: the I2C address follows A1 and A0") {
  CHECK_EQ(s::i2c_address(0, 0), 0x74u);
  CHECK_EQ(s::i2c_address(0, 1), 0x75u);
  CHECK_EQ(s::i2c_address(1, 1), 0x77u);
}

TEST_CASE("si534x: bring-up follows the device's order and timing") {
  rig r;
  const auto id = r.syn.bring_up(plan);
  REQUIRE(id);
  CHECK_EQ(id->part, 0x5340u);
  CHECK_EQ(id->grade, 1u);
  CHECK(id->fractional());
  CHECK(r.syn.loaded());
  CHECK_EQ(r.hw.early, 0u);         // nothing before DEVICE_READY
  CHECK_EQ(r.hw.before_io_vdd, 0u); // IO_VDD_SEL the first configuration write
  CHECK_EQ(r.hw.wrong_preamble, 0u);
  CHECK_EQ(r.hw.body_early, 0u); // the list after the 300 ms
  CHECK_EQ(r.hw.out_of_order, 0u);
  CHECK_EQ(r.hw.soft_resets, 1u);
  CHECK(r.hw.io_vdd_at >= r.hw.ready_after_us);
  CHECK(r.hw.io_vdd_at <= r.hw.preamble_at);
  CHECK(r.hw.body_at >= r.hw.preamble_at + 300'000);
  CHECK(r.hw.soft_reset_at >= r.hw.body_at);
  CHECK(r.hw.postamble_at >= r.hw.soft_reset_at);
  CHECK_EQ(r.hw.peek(0x0943), 1u);
  CHECK_EQ(r.hw.peek(0x0B24), 0xC3u);
  CHECK_EQ(r.hw.peek(0x0B25), 0x02u);
  for (const auto& w : plan)
    CHECK_EQ(r.hw.peek(w.address), w.value);
  // Locked within the bound, and the sticky flags of the relock cleared.
  const auto st = r.syn.read_status();
  REQUIRE(st);
  CHECK(st->locked());
  CHECK_EQ(st->sticky, 0u);
}

TEST_CASE("si534x: the list goes in bursts, and PAGE only when it changes") {
  rig r;
  REQUIRE(r.syn.wait_ready());
  REQUIRE(r.syn.select_io_3v3());
  REQUIRE(r.syn.identify());
  REQUIRE(r.syn.preamble());
  r.clock.wait_us(300'000);
  const auto before = r.bus.transactions();
  REQUIRE(r.syn.write_registers(plan));
  // Page 1: PAGE + 0x0102 + 0x0112..0x0114; page 2: PAGE + 0x0208..9 + 0x02FF (the wrap
  // ends the run); page 3: PAGE + 0x0300; page A: PAGE + 0x0A04.
  CHECK_EQ(r.bus.transactions() - before, 10u);
  CHECK_EQ(r.hw.peek(0x02FF), 0x12u);
  CHECK_EQ(r.hw.peek(0x0300), 0x34u);
  CHECK_EQ(r.hw.peek(0x0200), 0x00u); // no wrap-around write
}

TEST_CASE("si534x: a device that never becomes ready is not_ready, untouched, in bounded time") {
  rig r;
  r.hw.never_ready = true;
  const auto e = r.syn.bring_up(plan);
  REQUIRE(!e);
  CHECK(e.error() == sb::device_error::not_ready);
  CHECK_EQ(r.hw.writes, 0u);
  CHECK_EQ(r.hw.early, 0u);
  CHECK_EQ(r.clock.waited_us(), s::timing{}.ready_max_us); // the last look comes when it is over
}

TEST_CASE("si534x: another part is wrong_id, and nothing is configured") {
  rig r;
  r.hw.set(0x0003, 0x54); // an Si5440...
  const auto e = r.syn.bring_up(plan);
  REQUIRE(!e);
  CHECK(e.error() == sb::device_error::wrong_id);
  CHECK_EQ(r.hw.preamble_at, 0u);
  CHECK(!r.syn.loaded());
}

TEST_CASE("si534x: an older revision gets the old preamble and postamble values") {
  rig r;
  r.hw.set(0x0005, 1);
  REQUIRE(r.syn.bring_up(plan));
  CHECK_EQ(r.hw.wrong_preamble, 0u);
  CHECK_EQ(r.hw.peek(0x0B24), 0xDBu);
}

TEST_CASE("si534x: a device that never locks is not_ready after a bounded wait") {
  rig r;
  r.hw.never_locks = true;
  const auto e = r.syn.bring_up(plan);
  REQUIRE(!e);
  CHECK(e.error() == sb::device_error::not_ready);
  CHECK_EQ(r.syn.timeouts(), 1u);
  CHECK(r.syn.loaded()); // loaded, not locked: the caller sees which
}

TEST_CASE("si534x: an absent device is nak_address") {
  rig r;
  r.hw.nak = true;
  CHECK(r.syn.bring_up(plan).error() == sb::device_error::nak_address);
}

TEST_CASE("si534x: register lists that would undo bring-up are refused whole") {
  rig r;
  for (const s::reg_write bad :
       {s::reg_write{0x0201, 3}, s::reg_write{0x00FE, 0}, s::reg_write{0x001C, 1},
        s::reg_write{0x001E, 2}, s::reg_write{0x0B24, 0xC0}, s::reg_write{0x0B25, 0},
        s::reg_write{0x0943, 0x00}}) {
    const std::array<s::reg_write, 2> list{{{0x0102, 1}, bad}};
    CHECK(!s::list_writable(list, {}));
    CHECK(r.syn.bring_up(list).error() == sb::device_error::out_of_range);
  }
  CHECK_EQ(r.bus.transactions(), 0u);
  const std::array<s::reg_write, 1> keep{{{0x0943, 0x01}}};
  CHECK(s::list_writable(keep, {}));
  s::options o18;
  o18.io_3v3 = false;
  const std::array<s::reg_write, 1> clear{{{0x0943, 0x00}}};
  CHECK(s::list_writable(clear, o18));
}

TEST_CASE("si534x: steps out of order are refused before the bus") {
  rig r;
  CHECK(r.syn.select_io_3v3().error() == sb::device_error::sequence);
  CHECK(r.syn.identify().error() == sb::device_error::sequence);
  CHECK(r.syn.preamble().error() == sb::device_error::sequence);
  CHECK(r.syn.write_registers(plan).error() == sb::device_error::sequence);
  CHECK(r.syn.postamble().error() == sb::device_error::sequence);
  CHECK_EQ(r.bus.transactions(), 0u);
  REQUIRE(r.syn.wait_ready());
  REQUIRE(r.syn.identify());
  CHECK(r.syn.write_registers(plan).error() == sb::device_error::sequence); // no preamble
  CHECK(r.syn.postamble().error() == sb::device_error::sequence);
}

TEST_CASE("si534x: a bus error forgets the page, so the next access sets it again") {
  rig r;
  REQUIRE(r.syn.bring_up(plan));
  REQUIRE(r.syn.read8(0x0102));
  auto n = r.bus.transactions();
  REQUIRE(r.syn.read8(0x0103));
  CHECK_EQ(r.bus.transactions() - n, 2u); // the page is known: address, then read
  r.bus.inject(
      {.transaction = r.bus.transactions(), .at_byte = 1, .error = sb::bus_error::arbitration});
  CHECK(r.syn.read8(0x0103).error() == sb::device_error::arbitration);
  n = r.bus.transactions();
  const auto v = r.syn.read8(0x0102);
  REQUIRE(v);
  CHECK_EQ(*v, 1u);
  CHECK_EQ(r.bus.transactions() - n, 3u); // PAGE written again first
}

TEST_CASE("si534x: outputs are enabled and disabled through OUTALL_DISABLE_LOW") {
  rig r;
  REQUIRE(r.syn.bring_up({}));
  CHECK(!r.hw.outputs_enabled());
  REQUIRE(r.syn.enable_outputs(true));
  CHECK(r.hw.outputs_enabled());
  REQUIRE(r.syn.enable_outputs(false));
  CHECK(!r.hw.outputs_enabled());
}

TEST_CASE("si534x: status and sticky flags, and their clearing") {
  rig r;
  REQUIRE(r.syn.bring_up({}));
  r.hw.never_locks = true;
  auto st = r.syn.read_status();
  REQUIRE(st);
  CHECK(!st->locked());
  CHECK((st->sticky & s::status_bit::lol) != 0);
  r.hw.never_locks = false;
  st = r.syn.read_status();
  REQUIRE(st);
  CHECK(st->locked());
  CHECK((st->sticky & s::status_bit::lol) != 0); // latched
  REQUIRE(r.syn.clear_sticky());
  st = r.syn.read_status();
  REQUIRE(st);
  CHECK_EQ(st->sticky, 0u);
}

// --- N dividers and the DCO ---------------------------------------------------------------

TEST_CASE("si534x: read_divider gives the numerator and denominator") {
  rig r;
  REQUIRE(r.syn.bring_up({}));
  const auto d = r.syn.read_divider(0);
  REQUIRE(d);
  CHECK_EQ(d->num, m::si5340_model::nominal_num);
  CHECK_EQ(d->den, m::si5340_model::nominal_den);
  CHECK(r.syn.read_divider(4).error() == sb::device_error::out_of_range);
}

TEST_CASE("si534x: a numerator write takes effect at its update, whole") {
  rig r;
  REQUIRE(r.syn.bring_up({}));
  const std::uint64_t num = m::si5340_model::nominal_num - 12345;
  REQUIRE(r.syn.write_numerator(0, num));
  CHECK_EQ(r.hw.active_num(0), num);
  CHECK_EQ(r.hw.n0_updates, 2u); // the power-on value, then this one
  CHECK_EQ(r.hw.active_num(1), m::si5340_model::nominal_num);
  CHECK(r.syn.write_numerator(0, 0).error() == sb::device_error::out_of_range);
  CHECK(r.syn.write_numerator(0, s::num_max + 1).error() == sb::device_error::out_of_range);
  CHECK(r.syn.write_numerator(4, num).error() == sb::device_error::out_of_range);
}

TEST_CASE("si534x: a DCO step looks at the chip first, in 8 transactions") {
  rig r;
  REQUIRE(r.syn.bring_up({}));
  auto output = s::dco<driver>::open(r.syn, 0, 1e-6);
  REQUIRE(output);
  for (const double y : {5e-7, -5e-7, 0.0}) {
    const auto before = r.bus.transactions();
    REQUIRE(output->set_offset(y));
    // DEVICE_READY and the sticky flags two each, PAGE twice, the numerator, its update.
    CHECK_EQ(r.bus.transactions() - before, 8u);
  }
}

TEST_CASE("si534x: a chip that lost its power is restarted, whatever page the driver believes") {
  for (const std::uint16_t last : std::array<std::uint16_t, 3>{0x0302, 0x000C, 0x0A04}) {
    rig r;
    REQUIRE(r.syn.bring_up({}));
    auto output = s::dco<driver>::open(r.syn, 0, 1e-6);
    REQUIRE(output);
    REQUIRE(output->set_offset(5e-7));
    REQUIRE(r.syn.read8(last)); // the driver believes this page, and the chip starts on page 0
    r.hw.power_on();
    r.clock.advance(20'000);
    const auto writes = r.hw.writes; // all but those to PAGE
    for (int again = 0; again < 2; ++again) {
      const auto e = output->set_offset(-5e-7);
      REQUIRE(!e);
      CHECK(e.error() == sb::device_error::restarted);
    }
    const auto opened = s::dco<driver>::open(r.syn, 0, 1e-6);
    REQUIRE(!opened);
    CHECK(opened.error() == sb::device_error::restarted);
    CHECK_EQ(r.hw.writes, writes);
    CHECK_EQ(r.hw.early, 0u);
    CHECK(!output->known());
    CHECK(!r.syn.loaded());
    REQUIRE(r.syn.bring_up({}));
    CHECK(r.syn.loaded());
    REQUIRE(output->set_offset(-5e-7));
    CHECK(output->known());
    CHECK_EQ(r.hw.active_num(0), output->numerator());
  }
}

TEST_CASE("si534x: a chip that is not ready after its power came back is restarted, untouched") {
  rig r;
  REQUIRE(r.syn.bring_up({}));
  auto output = s::dco<driver>::open(r.syn, 0, 1e-6);
  REQUIRE(output);
  REQUIRE(r.syn.read8(0x0943)); // the page that bring_up needs first
  r.hw.power_on();
  const auto e = output->set_offset(5e-7);
  REQUIRE(!e);
  CHECK(e.error() == sb::device_error::restarted);
  CHECK_EQ(r.hw.early, 0u); // not even PAGE
  REQUIRE(r.syn.bring_up({}));
  CHECK_EQ(r.hw.peek(0x0943), 1u); // and not to page 0, where the chip started
}

TEST_CASE("si534x: the register model keeps its identity when it is written") {
  rig r;
  REQUIRE(r.syn.bring_up({}));
  REQUIRE(r.syn.write8(0x0003, 0x54));
  CHECK_EQ(r.hw.peek(0x0003), 0x53u);
}

TEST_CASE("si534x: a chip that locked by itself after a power loss is restarted too") {
  rig r;
  REQUIRE(r.syn.bring_up({}));
  auto output = s::dco<driver>::open(r.syn, 0, 1e-6);
  REQUIRE(output);
  r.hw.nvm_plan = true;
  r.hw.power_on();
  r.clock.advance(1'000'000);
  const auto status = r.syn.read_status(); // nothing wrong in the present flags
  REQUIRE(status);
  CHECK(status->locked());
  const auto e = output->set_offset(5e-7);
  REQUIRE(!e);
  CHECK(e.error() == sb::device_error::restarted);
  CHECK_EQ(r.hw.active_num(0), m::si5340_model::nominal_num);
}

TEST_CASE("si534x: steps of the program's own pass the look once the sticky flags are cleared") {
  rig r;
  CHECK(r.syn.check_running().error() == sb::device_error::sequence);
  CHECK(r.syn.write_numerator(0, 1).error() == sb::device_error::sequence);
  CHECK_EQ(r.bus.transactions(), 0u);
  REQUIRE(r.syn.wait_ready());
  REQUIRE(r.syn.select_io_3v3());
  REQUIRE(r.syn.identify());
  REQUIRE(r.syn.preamble());
  r.clock.wait_us(300'000);
  REQUIRE(r.syn.write_registers({}));
  REQUIRE(r.syn.postamble());
  REQUIRE(r.syn.wait_lock());
  REQUIRE(r.syn.clear_sticky());
  CHECK(r.syn.check_running().has_value());
  CHECK(s::dco<driver>::open(r.syn, 0, 1e-6).has_value());
}

TEST_CASE("si534x: a look that the bus fails is a bus error, and the chip stays loaded") {
  for (std::uint64_t at = 0; at < 6; ++at) {
    rig r;
    REQUIRE(r.syn.bring_up({}));
    REQUIRE(r.syn.write_numerator(0, m::si5340_model::nominal_num)); // page 3 selected
    const std::uint64_t updates = r.hw.n0_updates;
    r.bus.inject(
        {.transaction = r.bus.transactions() + at, .at_byte = 0, .error = sb::bus_error::timeout});
    const auto e = r.syn.write_numerator(0, m::si5340_model::nominal_num + 1);
    REQUIRE(!e);
    CHECK(e.error() == sb::device_error::timeout);
    CHECK(r.syn.loaded());
    CHECK_EQ(r.hw.n0_updates, updates);
    CHECK_EQ(r.syn.torn_writes(), 0u);
    CHECK(r.syn.write_numerator(0, m::si5340_model::nominal_num + 1).has_value());
  }
}

TEST_CASE("si534x: a numerator write cut short is never made active") {
  for (std::size_t at = 1; at <= 7; ++at) {
    rig r;
    REQUIRE(r.syn.bring_up({}));
    REQUIRE(r.syn.write_numerator(0, m::si5340_model::nominal_num)); // page 3 selected
    const std::uint64_t updates = r.hw.n0_updates;
    r.bus.inject({.transaction = r.bus.transactions() + 6, // after the look
                  .at_byte = at,
                  .error = sb::bus_error::nak_data});
    const auto e = r.syn.write_numerator(0, m::si5340_model::nominal_num + 0x0101'0101'01ull);
    REQUIRE(!e);
    // A refused byte, or (at 7, every byte sent) a STOP that failed: arbitration.
    CHECK(e.error() == (at < 7 ? sb::device_error::nak_data : sb::device_error::arbitration));
    CHECK_EQ(r.hw.n0_updates, updates); // no update after a torn numerator
    CHECK_EQ(r.hw.active_num(0), m::si5340_model::nominal_num);
    CHECK_EQ(r.syn.torn_writes(), 1u);
  }
}

TEST_CASE("si534x: a DCO offset sets the frequency, and its phase moves continuously") {
  rig r;
  REQUIRE(r.syn.bring_up({}));
  auto d = s::dco<driver>::open(r.syn, 0, 1e-6);
  REQUIRE(d);
  CHECK(d->resolution() < 1e-12);
  const double f0 = r.hw.frequency();
  CHECK(std::fabs(f0 - 10e6) < 1e-6);
  const long double p0 = r.hw.phase_cycles();
  // +1e-7 for one second: the output gains 1e-7 s, one cycle of 10 MHz.
  const auto y = d->set_offset(1e-7);
  REQUIRE(y);
  CHECK(std::fabs(*y - 1e-7) <= d->resolution());
  CHECK(std::fabs(r.hw.frequency() / f0 - 1.0 - *y) < 1e-15);
  r.clock.advance(1'000'000);
  REQUIRE(d->set_offset(0.0));
  CHECK_EQ(r.hw.active_num(0), m::si5340_model::nominal_num);
  r.clock.advance(1'000'000);
  const long double gained = r.hw.phase_cycles() - p0 - 2e7L;
  CHECK(std::fabs(static_cast<double>(gained) - 1e7 * *y) < 1e-6); // about one cycle
  CHECK(std::fabs(static_cast<double>(gained) - 1.0) < 1e-5);
  // Every numerator made active was one the driver meant: nominal, stepped, nominal.
  REQUIRE(r.hw.n0_updates >= 3);
  CHECK_EQ(r.hw.n0_history[r.hw.n0_updates - 3], m::si5340_model::nominal_num);
  CHECK_EQ(r.hw.n0_history[r.hw.n0_updates - 2],
           d->nominal().num - static_cast<std::uint64_t>(std::llround(
                                  static_cast<double>(d->nominal().num) * 1e-7 / (1 + 1e-7))));
  CHECK_EQ(r.hw.n0_history[r.hw.n0_updates - 1], m::si5340_model::nominal_num);
}

TEST_CASE("si534x: negative offsets, and offsets past the bound refused") {
  rig r;
  REQUIRE(r.syn.bring_up({}));
  auto d = s::dco<driver>::open(r.syn, 0, 2e-8);
  REQUIRE(d);
  const auto y = d->set_offset(-2e-8);
  REQUIRE(y);
  CHECK(r.hw.active_num(0) > m::si5340_model::nominal_num);
  CHECK(r.hw.frequency() < 10e6);
  const auto before = r.hw.n0_updates;
  CHECK(d->set_offset(2.1e-8).error() == sb::device_error::out_of_range);
  CHECK(d->set_offset(std::nan("")).error() == sb::device_error::out_of_range);
  CHECK(d->set_numerator(m::si5340_model::nominal_num / 2).error() ==
        sb::device_error::out_of_range);
  CHECK_EQ(r.hw.n0_updates, before);
  CHECK(std::fabs(d->offset() - *y) < 1e-18);
}

TEST_CASE("si534x: a DCO is refused on an integer-only divider or grade") {
  rig r;
  r.hw.set(0x0A04, 0x01); // N0's phase interpolator bypassed
  REQUIRE(r.syn.bring_up({}));
  CHECK(s::dco<driver>::open(r.syn, 0, 1e-6).error() == sb::device_error::unsupported);
  CHECK(s::dco<driver>::open(r.syn, 1, 1e-6).has_value());
  CHECK(s::dco<driver>::open(r.syn, 1, 0.0).error() == sb::device_error::out_of_range);
  rig c;
  c.hw.set(0x0004, 2); // grade C: integer only
  REQUIRE(c.syn.bring_up({}));
  CHECK(s::dco<driver>::open(c.syn, 0, 1e-6).error() == sb::device_error::unsupported);
}

TEST_CASE("si534x: a DCO whose update fails is not known until the next success") {
  rig r;
  REQUIRE(r.syn.bring_up({}));
  auto d = s::dco<driver>::open(r.syn, 0, 1e-6);
  REQUIRE(d);
  // The numerator burst goes through; the update write fails.
  r.bus.inject(
      {.transaction = r.bus.transactions() + 7, .at_byte = 0, .error = sb::bus_error::timeout});
  CHECK(d->set_offset(5e-8).error() == sb::device_error::timeout);
  CHECK(!d->known());
  REQUIRE(d->set_offset(5e-8));
  CHECK(d->known());
  CHECK(std::fabs(d->offset() - 5e-8) < 1e-12);
}
