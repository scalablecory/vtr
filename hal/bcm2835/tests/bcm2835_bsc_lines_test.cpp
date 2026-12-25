// The BSC I²C controller that is given its two lines (bsc_lines.hpp), over the register models
// of the BSC and of the GPIO block, whose wires a test holds low: the contract, a line that is
// low before a START, after a STOP or only for a moment, and what looking costs.
#include <cstdio>
#include <optional>
#include <utility>
#include <vtr/bcm2835/bsc.hpp>
#include <vtr/bcm2835/bsc_lines.hpp>
#include <vtr/bcm2835/testing/bsc_model.hpp>
#include <vtr/bcm2835/testing/bus_drive.hpp>
#include <vtr/bcm2835/testing/gpio_model.hpp>
#include <vtr/i2c/testing/contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using bcm2835::testing::bsc_model;
using bcm2835::testing::gpio_model;
using bcm2835::testing::vclock;
using i2c::address;
using i2c::error;
using i2c::message;
using i2c::testing::recorder;

namespace {

constexpr bcm2835::bsc_config board{.core_hz = 250'000'000, .max_hz = 400'000};
constexpr std::uint32_t sda = 2, scl = 3;

using bsc_bus = bsc_model::space::bus_type;
using lines = bcm2835::bus_lines<gpio_model::space::bus_type>;
using polled = bcm2835::bsc<bsc_bus, vclock, 8, 8, false, lines>;
using by_interrupt = bcm2835::bsc<bsc_bus, vclock, 8, 8, true, lines>;
using without = bcm2835::bsc<bsc_bus, vclock>;

template <class Controller>
struct fixture {
  using controller_type = Controller;
  fixed_buffer_pool<64, 16> pool;
  recorder t50, t51;
  bsc_model model;
  gpio_model wires;
  Controller ctl{model.s.bus(), model.clock, board, lines(wires.s.bus(), sda, scl)};
  fixture() {
    model.connect(0x50, t50);
    model.connect(0x51, t51);
    wires.drive(sda, true); // the board's pull-ups
    wires.drive(scl, true);
  }
  Controller& controller() { return ctl; }
  recorder& target() { return t50; }
  recorder& second() { return t51; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> work) {
    if constexpr (std::is_same_v<Controller, by_interrupt>)
      return bcm2835::testing::drive_on_line(
                 ctl, model, [this] { return model.irq(); }, std::move(work))
          .done;
    else
      return bcm2835::testing::drive(ctl, model, std::move(work));
  }
  void stretch_past_bound(std::uint32_t at) {
    model.stretch_armed = true;
    model.stretch_at = at;
    model.stretch_ns = time::milliseconds(30);
  }
  void inject(error e) { (e == error::timeout ? model.stall_next : model.fail_next) = true; }
};

template <class D>
task<void> send(D& to, lease bytes, message what, i2c::completion& out) {
  out = co_await to.transfer(std::move(bytes), what);
}
lease bytes(auto& f, std::uint32_t count) {
  lease buffer = f.buffer();
  for (std::byte& b : buffer.append(count))
    b = std::byte{0x5a};
  return buffer;
}

// Holds SDA low from the moment at which it has sent its `after`-th byte, as a target does
// that was cut off, or a wire that comes to touch ground.
class cut_off final : public i2c::sim::target {
public:
  cut_off(gpio_model& on, int after) : wires_(&on), left_(after) {}
  bool start(bool) noexcept override { return true; }
  bool write(std::uint8_t) noexcept override { return true; }
  std::uint8_t read(bool) noexcept override {
    if (--left_ == 0)
      wires_->drive(sda, false);
    return 0;
  }

private:
  gpio_model* wires_;
  int left_;
};

template <class Controller>
void passes_the_contract() {
  for (const char* const name : i2c::testing::case_names) {
    fixture<Controller> f;
    const auto r = i2c::testing::run_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  i2c contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                   r.expr);
    CHECK(r.ok());
    CHECK_EQ(f.model.violations, 0u);
    CHECK_EQ(f.wires.s.faults(), 0u);
  }
}

template <class Controller>
void low_before_the_start(std::uint32_t pin) {
  fixture<Controller> f;
  auto d = f.ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  f.wires.drive(pin, false);
  i2c::completion c;
  const time::instant asked = f.model.clock.t;
  REQUIRE(f.run(send(*d, bytes(f, 3), message::write_read(1, 2), c)));
  REQUIRE(!c.status.has_value());
  CHECK(c.status.error() == error::bus_stuck);
  CHECK_EQ(c.transferred, 0u);
  CHECK_EQ(c.buffer.size(), 3u);
  CHECK_EQ(f.model.transfers, 0u); // nothing was sent
  const time::duration took = f.model.clock.t - asked;
  CHECK(took >= time::microseconds(10) && took < time::microseconds(11)); // one clock at 100 kHz
  f.wires.drive(pin, true);
  REQUIRE(f.run(send(*d, bytes(f, 3), message::write_read(1, 2), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(c.transferred, 3u);
  CHECK_EQ(f.model.transfers, 1u); // and what comes next begins once
}

} // namespace

static_assert(i2c::controller<polled> && i2c::controller<by_interrupt>);
static_assert(sizeof(polled) > sizeof(without)); // and `without` has no field for it

TEST_CASE("bsc lines: a controller that looks passes the I2C contract, polled or by interrupt") {
  passes_the_contract<polled>();
  passes_the_contract<by_interrupt>();
}

TEST_CASE("bsc lines: a line that is low before a START is bus_stuck, and nothing is sent") {
  for (const std::uint32_t pin : {sda, scl}) {
    low_before_the_start<polled>(pin);
    low_before_the_start<by_interrupt>(pin);
  }
}

TEST_CASE("bsc lines: a line that goes low in a transaction is bus_stuck, not bytes of 0") {
  const auto read = [](auto& f, cut_off& target) {
    REQUIRE(f.model.connect(0x48, target));
    auto d = f.ctl.attach({address::seven(0x48), 400'000});
    REQUIRE(d.has_value());
    i2c::completion c;
    REQUIRE(f.run(send(*d, bytes(f, 3), message::write_read(1, 2), c)));
    REQUIRE(!c.status.has_value());
    CHECK(c.status.error() == error::bus_stuck);
    CHECK_EQ(c.transferred, 0u); // what it read is nothing
    f.wires.drive(sda, true);
    REQUIRE(f.run(send(*d, bytes(f, 3), message::write_read(1, 2), c)));
    CHECK(c.status.has_value());
    CHECK_EQ(c.transferred, 3u); // the next one is made, not taken for the one before
    CHECK_EQ(f.model.stops, 2u);
  };
  fixture<polled> f;
  cut_off target(f.wires, 1);
  read(f, target);
  fixture<by_interrupt> g;
  cut_off other(g.wires, 2);
  read(g, other);
}

TEST_CASE("bsc lines: a line that rises within one clock's time is no failure") {
  fixture<polled> f;
  auto d = f.ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  f.wires.drive(sda, false);
  i2c::completion c;
  auto work = send(*d, bytes(f, 1), message::write(1), c);
  work.handle().resume();
  CHECK(!f.ctl.poll());
  CHECK(f.ctl.next_due() == f.model.clock.t + time::nanoseconds(10'001));
  f.model.advance_to(f.model.clock.t + time::microseconds(9));
  CHECK(!f.ctl.poll());
  CHECK_EQ(f.model.transfers, 0u);
  f.wires.drive(sda, true);
  bcm2835::testing::settle(f.ctl, f.model);
  REQUIRE(work.done());
  CHECK(c.status.has_value());
  CHECK_EQ(c.transferred, 1u);
  CHECK_EQ(f.model.transfers, 1u);

  // The other way round: high at the last moment, seen by a poll that comes late.
  f.wires.drive(sda, false);
  auto late = send(*d, bytes(f, 1), message::write(1), c);
  late.handle().resume();
  CHECK(!f.ctl.poll());
  f.model.advance_to(f.model.clock.t + time::microseconds(50));
  f.wires.drive(sda, true);
  bcm2835::testing::settle(f.ctl, f.model);
  REQUIRE(late.done());
  CHECK(c.status.has_value());
}

TEST_CASE("bsc lines: looking costs two register reads for each transaction") {
  fixture<polled> f;
  auto d = f.ctl.attach({address::seven(0x50), 400'000});
  REQUIRE(d.has_value());
  const auto before = f.wires.s.reads();
  i2c::completion c;
  REQUIRE(f.run(send(*d, bytes(f, 20), message::write(20), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(f.wires.s.reads() - before, 2u);
}

TEST_CASE("bsc lines: a refused address keeps its name") {
  fixture<polled> f;
  auto d = f.ctl.attach({address::seven(0x33), 400'000});
  REQUIRE(d.has_value());
  i2c::completion c;
  REQUIRE(f.run(send(*d, bytes(f, 1), message::write(1), c)));
  REQUIRE(!c.status.has_value());
  CHECK(c.status.error() == error::nack_address);
}

TEST_CASE("bsc lines: pins of the bank's upper half are looked at in its second register") {
  gpio_model wires;
  wires.drive(44, true);
  wires.drive(45, true);
  bcm2835::bus_lines both(wires.s.bus(), 44, 45);
  CHECK(both.idle());
  wires.drive(45, false);
  CHECK(!both.idle());
  wires.drive(45, true);
  wires.drive(44, false);
  CHECK(!both.idle());
}
