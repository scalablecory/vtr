// The SiFive SPI controller against decision 0088's SPI contract suite over its register
// model, and what the suite does not reach: the divider, the block's set-up registers, the
// memory-mapped mode left, transfers longer than the FIFOs, a stall whose frames come late, a
// frame too many, the idle time between transactions, the queue.
#include <algorithm>
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sifive/spi.hpp>
#include <vtr/sifive/testing/spi_model.hpp>
#include <vtr/spi/testing/contract.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using sifive::testing::spi_model;
using sifive::testing::virtual_time;
using spi::error;
using spi::message;
using spi::testing::recorder;
namespace r = sifive::spi_regs;

namespace {

using bus = spi_model::space::bus_type;
template <std::size_t Depth = 8>
using spi_block = sifive::spi_controller<bus, virtual_time, Depth>;

constexpr std::uint32_t input_hz = 500'000'000;

struct done_hook : detached_hook {
  bool done = false;
  done_hook() noexcept {
    on_done = [](detached_hook* h) noexcept { static_cast<done_hook*>(h)->done = true; };
  }
};

// Polls the driver, and moves time on when it has nothing to do, until `t` ends.
template <class Driver>
bool drive(Driver& driver, spi_model& block, task<void> t) {
  done_hook hook;
  start_detached(std::move(t), &hook);
  for (int i = 0; i < 100'000 && !hook.done; ++i) {
    if (driver.poll())
      continue;
    const time::instant due = std::min(block.next_due(), driver.next_due());
    if (due == time::instant::max())
      break;
    block.advance_to(std::max(due, block.clock.at));
  }
  return hook.done;
}

struct fixture {
  using controller_type = spi_block<>;
  explicit fixture(bool flash = true)
      : block(input_hz, 4, flash), bound{input_hz, 4, flash},
        ctl(block.registers.bus(), block.clock, bound) {
    block.connect(0, parts[0]);
    block.connect(1, parts[1]);
  }
  controller_type& controller() { return ctl; }
  recorder& target(std::uint32_t cs) { return parts[cs]; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(ctl, block, std::move(t)); }
  void inject(error e, std::uint32_t after) {
    if (e == error::timeout) {
      block.stall_next = true;
      block.stall_after = after;
    } else {
      block.extra_next = 1;
    }
  }

  fixed_buffer_pool<256, 16> pool;
  recorder parts[2];
  spi_model block;
  sifive::spi_config bound;
  controller_type ctl;
};

static_assert(spi::controller<spi_block<>>);
static_assert(spi::device<spi_block<>::device>);

lease filled(fixture& f, std::uint32_t n, std::uint8_t first = 1) {
  lease buffer = f.buffer();
  auto bytes = buffer.append(n);
  for (std::uint32_t i = 0; i < n; ++i)
    bytes[i] = static_cast<std::byte>(first + i);
  return buffer;
}

template <class Device>
task<void> send(Device& device, lease buffer, message m, spi::completion& out,
                io::cancel_token token = {}) {
  out = co_await device.transfer(std::move(buffer), m, token);
}

spi::device_config at(std::uint32_t cs, std::uint32_t hz = 1'000'000) {
  return {.chip_select = cs, .max_hz = hz};
}

} // namespace

TEST_CASE("sifive spi: the controller passes the SPI contract over the register model") {
  for (const char* name : spi::testing::case_names) {
    fixture f;
    const auto result = spi::testing::run_case(f, name);
    if (!result.ok())
      std::fprintf(stderr, "  spi contract case %s failed at line %d: %s\n", result.suite_case,
                   result.line, result.expr);
    CHECK(result.ok());
    CHECK_EQ(f.block.violations, 0u);
    CHECK_EQ(f.block.registers.faults(), 0u);
  }
}

TEST_CASE("sifive spi: the divider is the smallest at or below the device's rate") {
  CHECK_EQ(sifive::spi_divider(500'000'000, 50'000'000), 4u);
  CHECK_EQ(sifive::spi_divider(500'000'000, 49'999'999), 5u);
  CHECK_EQ(sifive::spi_divider(500'000'000, 250'000'000), 0u);
  CHECK_EQ(sifive::spi_divider(500'000'000, 4'000'000'000), 0u);
  CHECK_EQ(sifive::spi_divider(8'192'000, 1'000), 4095u);
  CHECK(sifive::spi_divider(8'192'000, 999) > sifive::spi_max_div);
  fixture f;
  auto d = f.ctl.attach(at(0, 60'000'000));
  REQUIRE(d.has_value());
  CHECK_EQ(d->clock_hz(), 50'000'000u);
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 1), message::write(1), c)));
  CHECK_EQ(f.block.sckdiv, 4u);
  CHECK_EQ(f.block.hz(), 50'000'000u);
  CHECK_EQ(f.ctl.attach(at(1, 60'000)).error(), error::unsupported); // below 500 MHz / 8192
}

TEST_CASE("sifive spi: the memory-mapped mode is left only where the block has it") {
  fixture with;
  CHECK(!with.block.memory_mapped);
  fixture without(false); // the register is reserved there: a write would be a fault
  CHECK_EQ(without.block.registers.faults(), 0u);
  auto d = without.ctl.attach(at(0));
  REQUIRE(d.has_value());
  spi::completion c;
  CHECK(without.run(send(*d, filled(without, 3), message::write(3), c)));
  CHECK(c.status.has_value());

  // Told that there is none where there is one, transfers end at their bound.
  spi_model block(input_hz);
  spi_block<> ctl(block.registers.bus(), block.clock, {.input_hz = input_hz});
  auto blind = ctl.attach(at(0));
  REQUIRE(blind.has_value());
  CHECK(drive(ctl, block, send(*blind, filled(with, 3), message::write(3), c)));
  REQUIRE(!c.status.has_value());
  CHECK_EQ(c.status.error(), error::timeout);
  CHECK_EQ(ctl.timeouts(), 1u);
}

TEST_CASE("sifive spi: setup and hold are given in clock periods, rounded up") {
  fixture f;
  spi::device_config c = at(0); // 1 MHz: 1000 ns a period
  c.cs_setup_ns = 2'001;
  c.cs_hold_ns = 5'000;
  auto d = f.ctl.attach(c);
  REQUIRE(d.has_value());
  spi::completion done;
  const time::instant start = f.block.clock.at;
  CHECK(f.run(send(*d, filled(f, 1), message::write(1), done)));
  CHECK_EQ(f.block.delay0, 5u << 16 | 3u);
  CHECK_EQ((f.block.clock.at - start).ns, (3 + 8) * 1'000);
  c = at(1);
  c.cs_setup_ns = 255'000;
  CHECK(f.ctl.attach(c).has_value());
  c.cs_setup_ns = 255'001;
  CHECK_EQ(f.ctl.attach(c).error(), error::unsupported);
  c.cs_setup_ns = 0;
  c.cs_hold_ns = 255'001;
  CHECK_EQ(f.ctl.attach(c).error(), error::unsupported);
}

TEST_CASE("sifive spi: what the block cannot do, or is not told of, is refused at attach") {
  fixture f;
  spi::device_config c = at(0);
  c.word_bits = 7;
  CHECK_EQ(f.ctl.attach(c).error(), error::unsupported);
  c = at(0);
  c.duplex = spi::duplex::half;
  CHECK_EQ(f.ctl.attach(c).error(), error::unsupported);
  CHECK_EQ(f.ctl.attach(at(4)).error(), error::invalid_argument);
  auto first = f.ctl.attach(at(0));
  CHECK_EQ(f.ctl.attach(at(0)).error(), error::in_use);
  first = {};
  CHECK(f.ctl.attach(at(0)).has_value());

  for (const sifive::spi_config bad :
       {sifive::spi_config{}, sifive::spi_config{.input_hz = input_hz, .chip_selects = 0},
        sifive::spi_config{.input_hz = input_hz, .chip_selects = 5},
        sifive::spi_config{.input_hz = input_hz, .slack = time::nanoseconds(-1)}}) {
    CHECK(!bad.valid());
    spi_block<> ctl(f.block.registers.bus(), f.block.clock, bad);
    CHECK_EQ(ctl.attach(at(0)).error(), error::invalid_argument);
  }
  // A clock below 1 Hz.
  spi_block<> slow(f.block.registers.bus(), f.block.clock, {.input_hz = 3});
  CHECK_EQ(slow.attach(at(0, 1)).error(), error::unsupported);
}

TEST_CASE("sifive spi: an active-high chip select idles low from attach and is asserted high") {
  fixture f;
  spi::device_config c = at(1);
  c.cs = spi::cs_polarity::active_high;
  auto high = f.ctl.attach(c);
  auto low = f.ctl.attach(at(0));
  REQUIRE(high.has_value() && low.has_value());
  CHECK(!f.block.line(1));
  CHECK(f.block.line(0) && f.block.line(2));
  spi::completion done;
  CHECK(f.run(send(*high, filled(f, 2), message::write(2), done)));
  CHECK(f.parts[1].config.cs == spi::cs_polarity::active_high);
  CHECK(f.run(send(*low, filled(f, 2), message::write(2), done)));
  CHECK(f.parts[0].config.cs == spi::cs_polarity::active_low);
  CHECK(!f.block.line(1) && f.block.line(0));
  high = {};
  auto again = f.ctl.attach(at(1)); // bound anew, the line follows its new polarity
  CHECK(f.block.line(1));
}

TEST_CASE("sifive spi: a transfer longer than the FIFOs moves every byte under one select") {
  fixture f;
  auto d = f.ctl.attach(at(0, 50'000'000));
  REQUIRE(d.has_value());
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 200), message::exchange(200), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(c.transferred, 200u);
  CHECK_EQ(f.block.frames, 200u);
  CHECK_EQ(f.parts[0].selects, 1u);
  CHECK_EQ(f.parts[0].deselects, 1u);
  CHECK_EQ(f.block.violations, 0u);
}

TEST_CASE("sifive spi: polled late, no frame is lost at a full receive FIFO") {
  fixture f;
  auto d = f.ctl.attach(at(0));
  REQUIRE(d.has_value());
  spi::completion c;
  done_hook hook;
  start_detached(send(*d, filled(f, 60), message::exchange(60), c), &hook);
  for (int i = 0; i < 100 && !hook.done; ++i) {
    f.ctl.poll();
    f.block.advance_to(f.block.clock.at + time::microseconds(100)); // 12 frames' time
  }
  REQUIRE(hook.done);
  CHECK(c.status.has_value());
  CHECK_EQ(f.block.frames, 60u);
  CHECK_EQ(f.block.violations, 0u);
}

TEST_CASE("sifive spi: frames that come late reach no device and are not the next one's") {
  fixture f;
  auto d = f.ctl.attach(at(0));
  auto other = f.ctl.attach(at(1));
  REQUIRE(d.has_value() && other.has_value());
  f.inject(error::timeout, 2);
  const time::instant start = f.block.clock.at;
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 6), message::write(6), c)));
  REQUIRE(!c.status.has_value());
  CHECK_EQ(c.status.error(), error::timeout);
  CHECK_EQ(c.transferred, 2u);
  CHECK_EQ(c.buffer.size(), 6u);
  CHECK_EQ(f.ctl.timeouts(), 1u);
  CHECK(!f.parts[0].selected);
  // Twice 52 clocks of 1 us (6 bytes, the setup and the hold, and 2) and the slack.
  CHECK_EQ((f.block.clock.at - start).ns, 2 * 52 * 1'000 + time::milliseconds(2).ns);

  f.parts[1].respond({0xa1, 0xa2});
  CHECK(f.run(send(*other, filled(f, 2), message::exchange(2), c)));
  REQUIRE(c.status.has_value());
  CHECK(c.buffer.bytes()[0] == std::byte{0xa1} && c.buffer.bytes()[1] == std::byte{0xa2});
  CHECK(f.parts[1].got({1, 2}));
  CHECK_EQ(f.parts[0].words, 2u);
  CHECK_EQ(f.block.to_nobody, 4u);
  CHECK_EQ(f.block.violations, 0u);
}

TEST_CASE("sifive spi: a block that never moves ends every transaction at its bound") {
  fixture f;
  auto d = f.ctl.attach(at(0));
  REQUIRE(d.has_value());
  f.inject(error::timeout, 0);
  f.block.stall_time = time::seconds(3600);
  spi::completion c;
  for (std::uint64_t i = 1; i <= 3; ++i) {
    CHECK(f.run(send(*d, filled(f, 4), message::write(4), c)));
    REQUIRE(!c.status.has_value());
    CHECK_EQ(c.status.error(), error::timeout);
    CHECK_EQ(c.transferred, 0u);
    CHECK_EQ(f.ctl.timeouts(), i);
  }
  CHECK(f.block.clock.at.ns < time::milliseconds(10).ns);
}

TEST_CASE("sifive spi: frames more than were sent are fault, and not the next one's") {
  fixture f;
  auto d = f.ctl.attach(at(0));
  REQUIRE(d.has_value());
  f.block.extra_next = 3;
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 2), message::write(2), c)));
  REQUIRE(!c.status.has_value());
  CHECK_EQ(c.status.error(), error::fault);
  f.parts[0].respond({0xb1});
  CHECK(f.run(send(*d, filled(f, 1), message::exchange(1), c)));
  CHECK(c.status.has_value());
  CHECK(c.buffer.bytes()[0] == std::byte{0xb1});
}

TEST_CASE("sifive spi: a device's next transaction waits out its chip select's idle time") {
  fixture f;
  spi::device_config c = at(0);
  c.cs_idle_ns = 50'000;
  auto d = f.ctl.attach(c);
  REQUIRE(d.has_value());
  spi::completion done;
  CHECK(f.run(send(*d, filled(f, 1), message::write(1), done)));
  const time::instant end = f.block.clock.at;
  CHECK(f.run(send(*d, filled(f, 1), message::write(1), done)));
  CHECK_EQ((f.block.clock.at - end).ns, 50'000 + 9 * 1'000);
  CHECK_EQ(f.block.transactions, 2u);
}

TEST_CASE("sifive spi: the cancel of a queued transfer makes poll() due") {
  fixture f;
  auto d = f.ctl.attach(at(0));
  REQUIRE(d.has_value());
  io::cancel_source source;
  spi::completion a, b, c;
  f.block.stall_next = true; // the one in flight ends only at its bound
  start_detached(send(*d, filled(f, 4), message::write(4), a));
  start_detached(send(*d, filled(f, 4), message::write(4), b, source.token()));
  f.ctl.poll();
  CHECK(f.ctl.next_due() > f.block.clock.at);
  source.request_cancel();
  CHECK(f.ctl.next_due() <= f.block.clock.at);
  f.ctl.poll();
  REQUIRE(!b.status.has_value());
  CHECK_EQ(b.status.error(), error::canceled);
  CHECK(f.ctl.next_due() > f.block.clock.at); // the one in flight goes on
  CHECK(f.run(send(*d, filled(f, 1), message::write(1), c)));
  REQUIRE(!a.status.has_value());
  CHECK_EQ(a.status.error(), error::timeout);
}

TEST_CASE("sifive spi: a canceled wait for one select's idle time does not delay another's") {
  fixture f;
  spi::device_config slow_config = at(0);
  slow_config.cs_idle_ns = 1'000'000'000;
  auto slow = f.ctl.attach(slow_config), other = f.ctl.attach(at(1));
  REQUIRE((slow.has_value() && other.has_value()));
  spi::completion a, b, c;
  REQUIRE(f.run(send(*slow, filled(f, 1), message::write(1), a)));
  io::cancel_source source;
  start_detached(send(*slow, filled(f, 1), message::write(1), b, source.token()));
  f.ctl.poll(); // waits out chip select 0's second
  CHECK(f.ctl.next_due() > f.block.clock.at);
  source.request_cancel();
  f.ctl.poll();
  REQUIRE(!b.status.has_value());
  CHECK_EQ(b.status.error(), error::canceled);
  start_detached(send(*other, filled(f, 1), message::write(1), c));
  CHECK(f.ctl.next_due() <= f.block.clock.at);
  REQUIRE(f.run(send(*other, filled(f, 1), message::write(1), a)));
  CHECK(c.status.has_value());
}

TEST_CASE("sifive spi: a full queue refuses at once; an abandoned transfer keeps its lease") {
  spi_model block(input_hz);
  recorder part;
  block.connect(0, part);
  spi_block<2> ctl(block.registers.bus(), block.clock,
                   {.input_hz = input_hz, .flash_interface = true});
  fixed_buffer_pool<64, 4> pool;
  auto d = ctl.attach(at(0));
  REQUIRE(d.has_value());
  const auto one = [&] {
    lease buffer = pool.try_acquire();
    buffer.append(1);
    return buffer;
  };
  spi::completion c1, c2, c3;
  done_hook refused;
  {
    auto dropped = send(*d, one(), message::write(1), c1);
    dropped.handle().resume();
    start_detached(send(*d, one(), message::write(1), c2));
    start_detached(send(*d, one(), message::write(1), c3), &refused);
    CHECK(refused.done);
    REQUIRE(!c3.status.has_value());
    CHECK_EQ(c3.status.error(), error::no_buffer_space);
    c3.buffer.reset();
    ctl.poll();
  }
  CHECK_EQ(ctl.table_stats().abandoned, 1u);
  CHECK_EQ(pool.available(), 2u);
  while (ctl.in_flight() > 0) {
    if (!ctl.poll())
      block.advance_to(std::min(block.next_due(), ctl.next_due()));
  }
  CHECK(c2.status.has_value());
  c2.buffer.reset();
  CHECK_EQ(pool.available(), 4u);
  CHECK_EQ(part.deselects, 2u);
}
