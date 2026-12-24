// bcm2835 BSC: the I²C controller against decision 0088's contract suite over the register
// model (bsc_model.hpp), and what the contract does not reach: the divider, delays and
// stretch timeout written for each device, repeated STARTs queued behind a write (and the
// STOP and START when the controller finished first), transfers longer than the FIFO, a
// refused repeated START, the last byte before a repeated START refused, a read that is
// not last, a stall, a controller that finishes early, the queue and abandoned transfers.
#include <algorithm>
#include <cstdio>
#include <vtr/bcm2835/bsc.hpp>
#include <vtr/bcm2835/testing/bsc_model.hpp>
#include <vtr/bcm2835/testing/bus_drive.hpp>
#include <vtr/i2c/testing/contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using bcm2835::testing::bsc_model;
using bcm2835::testing::drive;
using i2c::address;
using i2c::error;
using i2c::message;
using i2c::testing::recorder;

namespace {

using model_bus = bsc_model::space::bus_type;
using bsc_t = bcm2835::bsc<model_bus, bcm2835::testing::vclock>;

constexpr bcm2835::bsc_config board{.core_hz = 250'000'000, .max_hz = 400'000};

struct fixture {
  fixture() {
    m.connect(0x50, t50);
    m.connect(0x51, t51);
  }
  using controller_type = bsc_t;
  fixed_buffer_pool<64, 16> pool;
  recorder t50, t51;
  bsc_model m;
  bsc_t ctl{m.s.bus(), m.clock, board};
  bsc_t& controller() { return ctl; }
  recorder& target() { return t50; }
  recorder& second() { return t51; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(ctl, m, std::move(t)); }
  void stretch_past_bound(std::uint32_t at) {
    m.stretch_armed = true;
    m.stretch_at = at;
    m.stretch_ns = time::milliseconds(30);
  }
  void inject(error e) {
    if (e == error::timeout)
      m.stall_next = true;
    else
      m.fail_next = true;
  }
};

static_assert(i2c::controller<bsc_t>);
static_assert(i2c::device<bsc_t::device>);

lease filled(fixture& f, std::uint32_t n, std::uint8_t first = 1) {
  lease l = f.buffer();
  auto s = l.append(n);
  for (std::uint32_t i = 0; i < n; ++i)
    s[i] = static_cast<std::byte>(first + i);
  return l;
}

template <class D>
task<void> send(D& d, lease l, message m, i2c::completion& out, io::cancel_token t = {}) {
  out = co_await d.transfer(std::move(l), m, t);
}

// A target that takes writes and answers reads but refuses a read START.
class no_read_target final : public i2c::sim::target {
public:
  bool start(bool read) noexcept override { return !read; }
  bool write(std::uint8_t) noexcept override { return true; }
  std::uint8_t read(bool) noexcept override { return 0; }
};

// Holds SCL a fixed time before each byte.
class slow_target final : public i2c::sim::target {
public:
  bool start(bool) noexcept override { return true; }
  bool write(std::uint8_t) noexcept override { return true; }
  std::uint8_t read(bool) noexcept override { return 0x5a; }
  std::uint32_t stretch_ns() noexcept override { return 50'000; }
};

} // namespace

TEST_CASE("bsc: the controller passes the I2C contract over the register model") {
  for (const char* name : i2c::testing::case_names) {
    fixture f;
    const auto r = i2c::testing::run_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  i2c contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                   r.expr);
    CHECK(r.ok());
    CHECK_EQ(f.m.violations, 0u);
    CHECK_EQ(f.m.s.faults(), 0u);
  }
}

namespace {
using irq_bsc_t = bcm2835::bsc<model_bus, bcm2835::testing::vclock, 8, 8, true>;

// The fixture with an interrupt-driven controller, polled only when its line is high or
// next_due() has come.
struct irq_fixture : fixture {
  using controller_type = irq_bsc_t;
  irq_bsc_t irq_ctl{m.s.bus(), m.clock, board};
  bcm2835::testing::line_run last;
  time::duration latency{}; // from the line or next_due() to the poll
  bool dead = false;        // the line never reaches the CPU
  irq_bsc_t& controller() { return irq_ctl; }
  bool run(task<void> t) {
    last = bcm2835::testing::drive_on_line(
        irq_ctl, m, [this] { return !dead && m.irq(); }, std::move(t), 20000, latency);
    return last.done;
  }
};
} // namespace

TEST_CASE("bsc: interrupt-driven, it passes the I2C contract and releases its line") {
  for (const char* name : i2c::testing::case_names) {
    irq_fixture f;
    const auto r = i2c::testing::run_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  i2c contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                   r.expr);
    CHECK(r.ok());
    CHECK_EQ(f.m.violations, 0u);
    CHECK_EQ(f.last.stuck_high, 0u);
    CHECK_EQ(f.irq_ctl.missed_restarts(), 0u);
    CHECK(!f.m.irq());
  }
}

TEST_CASE("bsc: interrupts refill and drain a long transfer, and DONE is one more") {
  irq_fixture f;
  auto d = f.irq_ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 40), message::write(40), c)));
  CHECK(c.status.has_value());
  // The start with 16 bytes, two refills of 13 as the FIFO falls to 3 (the last 11), DONE.
  CHECK_EQ(f.last.polls, 1u + 2u + 1u);
  // START, address, 40 bytes and STOP of 10 us clocks: at DONE, not at the bound.
  CHECK_EQ(f.m.clock.t.ns, (1 + 9 + 40 * 9 + 1) * 10'000);
  CHECK(f.run(send(*d, filled(f, 40), message::read(40), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(f.last.polls, 1u + 3u + 1u); // at 12, 24 and 36 bytes
  CHECK_EQ(f.ctl.timeouts() + f.irq_ctl.timeouts(), 0u);
}

TEST_CASE("bsc: its interrupts lost, a transfer the FIFO holds ends at the bound") {
  irq_fixture f;
  f.dead = true;
  auto d = f.irq_ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 10), message::write(10), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(c.transferred, 10u);
  CHECK_EQ(f.last.polls, 2u);
  CHECK(f.m.clock.t.ns > 2 * 10 * 9 * 10'000);
  // Longer than the FIFO, nobody refills it: timeout at the bound, the buffer back.
  CHECK(f.run(send(*d, filled(f, 40), message::write(40), c)));
  REQUIRE(!c.status.has_value());
  CHECK_EQ(c.status.error(), error::timeout);
  CHECK_EQ(c.buffer.size(), 40u);
  CHECK_EQ(f.irq_ctl.timeouts(), 1u);
  // With the line back, the next transfer is whole.
  f.dead = false;
  CHECK(f.run(send(*d, filled(f, 40), message::write(40), c)));
  CHECK(c.status.has_value());
}

TEST_CASE("bsc: interrupt-driven, a repeated START is queued in time after any write length") {
  // Every poll comes 4 SCL clocks after what asked for it: 40 us.
  constexpr std::uint32_t hz = 100'000;
  for (const auto late : {time::microseconds(0), time::microseconds(40)})
    for (std::uint32_t n = 1; n <= 40; ++n) {
      irq_fixture f;
      f.latency = late;
      auto d = f.irq_ctl.attach({address::seven(0x50), hz});
      REQUIRE(d.has_value());
      i2c::completion c;
      CHECK(f.run(send(*d, filled(f, n + 2), message::write_read(n, 2), c)));
      CHECK(c.status.has_value());
      CHECK_EQ(f.m.restarts, 1u);
      CHECK_EQ(f.m.stops, 1u);
      CHECK_EQ(f.irq_ctl.missed_restarts(), 0u);
      // A few looks for the write's end, not one a byte.
      CHECK(f.last.polls <= 10u);
    }
}

TEST_CASE("bsc: the divider, delays and stretch timeout follow the device's rate") {
  static_assert(bcm2835::bsc_divider(250'000'000, 100'000) == 2500);
  static_assert(bcm2835::bsc_divider(250'000'000, 400'000) == 626); // 625 is odd: up to even
  static_assert(bcm2835::bsc_divider(250'000'000, 1'000'000'000) == 2);
  fixture f;
  // CDIV's 16 bits, rounded down to even: 65534 is the slowest.
  CHECK_EQ(bcm2835::bsc_divider(250'000'000, 3'815), 65532u);
  CHECK_EQ(bcm2835::bsc_divider(250'000'000, 3'814), 0u);
  CHECK_EQ(bcm2835::bsc_divider(65534, 1), 65534u);
  CHECK_EQ(bcm2835::bsc_divider(65535, 1), 0u);
  auto slow = f.ctl.attach({address::seven(0x50), 100'000});
  auto fast = f.ctl.attach({address::seven(0x51), 1'000'000}); // the board caps it at 400 kHz
  REQUIRE(slow.has_value());
  REQUIRE(fast.has_value());
  CHECK_EQ(slow->clock_hz(), 100'000u);
  CHECK_EQ(fast->clock_hz(), 250'000'000u / 626);
  i2c::completion c;
  CHECK(f.run(send(*slow, filled(f, 1), message::write(1), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(f.m.last_div, 2500u);
  CHECK_EQ(f.m.last_del, (156u << 16) | 625u); // FEDL CDIV/16, REDL CDIV/4
  CHECK_EQ(f.m.last_clkt, 2500u);              // 25 ms of 100 kHz clocks
  CHECK(f.run(send(*fast, filled(f, 1), message::write(1), c)));
  CHECK_EQ(f.m.last_div, 626u);
  CHECK_EQ(f.m.last_clkt, 9984u);
  CHECK_EQ(f.ctl.attach({address::ten(0x123), 100'000}).error(), error::unsupported);
  CHECK_EQ(f.ctl.attach({address::seven(0x52), 3'000}).error(), error::unsupported);
  auto slowest = f.ctl.attach({address::seven(0x50 + 3), 4'000});
  REQUIRE(slowest.has_value());
  CHECK(f.run(send(*slowest, filled(f, 1), message::write(1), c)));
  CHECK_EQ(f.m.last_div, 62'500u); // past the 32768 that a CDIV of 0 stands for
  bsc_model m2;
  bcm2835::bsc<model_bus, bcm2835::testing::vclock> nocore(m2.s.bus(), m2.clock, {});
  CHECK_EQ(nocore.attach({address::seven(0x50), 100'000}).error(), error::unsupported);
  CHECK_EQ(f.m.violations, 0u);
}

TEST_CASE("bsc: the stretch timeout saturates at TOUT's 16 bits") {
  fixture f;
  auto d = f.ctl.attach({address::seven(0x50), 400'000}); // 399 kHz * 25 ms = 9984 clocks
  REQUIRE(d.has_value());
  bsc_model m;
  bcm2835::bsc_config c = board;
  c.stretch_bound = time::seconds(1);
  bsc_t ctl(m.s.bus(), m.clock, c);
  recorder t;
  m.connect(0x50, t);
  auto dd = ctl.attach({address::seven(0x50), 400'000});
  REQUIRE(dd.has_value());
  fixed_buffer_pool<64, 2> pool;
  lease l = pool.try_acquire();
  l.append(1);
  i2c::completion r;
  CHECK(drive(ctl, m, send(*dd, std::move(l), message::write(1), r)));
  CHECK(r.status.has_value());
  CHECK_EQ(m.last_clkt, 0xffffu);
}

TEST_CASE("bsc: a write then a read is one transfer with a repeated START") {
  fixture f;
  auto d = f.ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  f.t50.respond({0xaa, 0xbb});
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 3), message::write_read(1, 2), c)));
  REQUIRE(c.status.has_value());
  CHECK_EQ(f.m.transfers, 1u);
  CHECK_EQ(f.m.restarts, 1u);
  CHECK_EQ(f.m.stops, 1u);
  CHECK_EQ(f.ctl.missed_restarts(), 0u);
  CHECK(f.t50.got({1}));
  CHECK_EQ(static_cast<int>(c.buffer.bytes()[1]), 0xaa);
  CHECK_EQ(static_cast<int>(c.buffer.bytes()[2]), 0xbb);
}

namespace {
constexpr bcm2835::bsc_config lenient_board{
    .core_hz = 250'000'000, .max_hz = 400'000, .restart_may_become_stop_start = true};

// One transaction at 100 kHz to a target that answers 0x42, its polls placed by the test.
template <class Ctl>
struct late_run {
  explicit late_run(const bcm2835::bsc_config& cfg, message m, std::uint32_t bytes)
      : ctl(bed.m.s.bus(), bed.m.clock, cfg), device(ctl.attach({address::seven(0x50), 100'000})) {
    REQUIRE(device.has_value());
    bed.t50.respond({0x42});
    start_detached(send(*device, filled(bed, bytes), m, got), &hook);
    ctl.poll(); // started, the first segment in the FIFO
  }
  // START, address and the first segment's `bytes`: the model now sends the STOP, DONE not
  // yet set, and a poll sees every byte gone and queues the next segment's START.
  void poll_in_the_stop(int bytes) {
    for (int i = 0; i < 2 + bytes; ++i)
      bed.m.advance_to(bed.m.next_due());
    CHECK_EQ(bed.m.stops, 0u);
    ctl.poll();
    bed.m.advance_to(bed.m.next_due());
    CHECK_EQ(bed.m.stops, 1u);
    CHECK_EQ(bed.m.transfers, 2u);
  }
  void nobody_polls() { bed.m.advance_to(bed.m.clock.t + time::milliseconds(1)); }
  void finish() {
    bcm2835::testing::settle(ctl, bed.m);
    REQUIRE(hook.done);
    CHECK_EQ(bed.m.violations, 0u);
    CHECK_EQ(bed.m.aborts, 0u);
  }
  void check_fault(std::uint32_t moved) {
    REQUIRE(!got.status.has_value());
    CHECK_EQ(got.status.error(), error::fault);
    CHECK_EQ(got.transferred, moved);
    CHECK_EQ(ctl.missed_restarts(), 1u);
  }
  fixture bed;
  Ctl ctl;
  i2c::result<typename Ctl::device_type> device;
  i2c::completion got;
  bcm2835::testing::done_hook hook;
};
} // namespace

TEST_CASE("bsc: a repeated START that comes too late is fault, counted, and nothing is read") {
  late_run<bsc_t> r(board, message::write_read(1, 1), 2);
  r.nobody_polls();
  CHECK_EQ(r.bed.m.stops, 1u); // the write ended with STOP
  r.finish();
  r.check_fault(1);
  CHECK_EQ(r.bed.m.transfers, 1u); // the read was not sent
  CHECK_EQ(r.bed.t50.read_starts, 0u);
  // The next one, polled in time, is whole.
  r.bed.t50.respond({0x43});
  CHECK(drive(r.ctl, r.bed.m, send(*r.device, filled(r.bed, 2), message::write_read(1, 1), r.got)));
  CHECK(r.got.status.has_value());
  CHECK_EQ(static_cast<int>(r.got.buffer.bytes()[1]), 0x43);
  CHECK_EQ(r.ctl.missed_restarts(), 1u);
}

TEST_CASE("bsc: where STOP and START will do, a late repeated START goes on, counted") {
  late_run<bsc_t> r(lenient_board, message::write_read(1, 1), 2);
  r.nobody_polls();
  r.finish();
  CHECK(r.got.status.has_value());
  CHECK_EQ(static_cast<int>(r.got.buffer.bytes()[1]), 0x42);
  CHECK_EQ(r.ctl.missed_restarts(), 1u);
  CHECK_EQ(r.bed.m.transfers, 2u);
  CHECK_EQ(r.bed.m.stops, 2u);
}

TEST_CASE("bsc: a START queued while the STOP goes out ends on the bus, and is fault") {
  late_run<bsc_t> r(board, message::write_read(1, 1), 2);
  r.poll_in_the_stop(1);
  r.finish();
  r.check_fault(1);
  CHECK_EQ(r.bed.m.transfers, 2u); // not started a third time
  CHECK_EQ(r.bed.m.stops, 2u);     // nor stopped in the middle
}

TEST_CASE("bsc: a segment sent after a STOP is the last of its transaction") {
  const auto m =
      message::write(1).then(i2c::segment_kind::write, 2).then(i2c::segment_kind::read, 1);
  late_run<bsc_t> r(board, m, 4);
  r.poll_in_the_stop(1);
  r.finish();
  r.check_fault(1);
  CHECK_EQ(r.bed.m.transfers, 2u);
  CHECK_EQ(r.bed.m.stops, 2u);
  CHECK_EQ(r.bed.t50.read_starts, 0u);
}

TEST_CASE("bsc: where STOP and START will do, a START queued in the STOP is taken once") {
  late_run<bsc_t> r(lenient_board, message::write_read(1, 1), 2);
  r.poll_in_the_stop(1);
  r.finish();
  CHECK(r.got.status.has_value());
  CHECK_EQ(static_cast<int>(r.got.buffer.bytes()[1]), 0x42);
  CHECK_EQ(r.ctl.missed_restarts(), 1u);
  CHECK_EQ(r.bed.m.transfers, 2u); // not started a third time
  CHECK_EQ(r.bed.m.stops, 2u);
}

TEST_CASE("bsc: a read that ended before any poll saw how it began is fault") {
  // The START went out behind a STOP, and by the next poll nothing shows it.
  late_run<bsc_t> r(board, message::write_read(1, 1), 2);
  r.poll_in_the_stop(1);
  r.nobody_polls();
  CHECK_EQ(r.bed.m.stops, 2u);
  r.finish();
  r.check_fault(1);
  // The same with interrupts, the START queued after the look that was due.
  late_run<irq_bsc_t> i(board, message::write_read(1, 1), 2);
  i.poll_in_the_stop(1);
  i.nobody_polls();
  i.finish();
  i.check_fault(1);
}

TEST_CASE("bsc: interrupt-driven, a START queued in time needs no poll before the end") {
  late_run<irq_bsc_t> r(board, message::write_read(1, 1), 2);
  r.bed.m.advance_to(r.ctl.next_due()); // the look for the write's last byte
  while (r.bed.m.restarts == 0) {
    r.ctl.poll();
    r.bed.m.advance_to(std::min(r.bed.m.next_due(), r.ctl.next_due()));
    REQUIRE(r.bed.m.stops == 0u);
  }
  r.nobody_polls();
  r.finish();
  CHECK(r.got.status.has_value());
  CHECK_EQ(static_cast<int>(r.got.buffer.bytes()[1]), 0x42);
  CHECK_EQ(r.ctl.missed_restarts(), 0u);
}

TEST_CASE("bsc: segments of one byte each chain one START at a time") {
  fixture f;
  auto d = f.ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  f.t50.respond({0x42});
  i2c::completion c;
  const auto m =
      message::write(1).then(i2c::segment_kind::write, 1).then(i2c::segment_kind::read, 1);
  CHECK(f.run(send(*d, filled(f, 3), m, c)));
  CHECK(c.status.has_value());
  CHECK_EQ(f.m.transfers, 1u);
  CHECK_EQ(f.m.restarts, 2u);
  CHECK(f.t50.got({1, 2}));
}

TEST_CASE("bsc: transfers longer than the FIFO move every byte") {
  fixture f;
  auto d = f.ctl.attach({address::seven(0x50), 400'000});
  REQUIRE(d.has_value());
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 40), message::write(40), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(c.transferred, 40u);
  CHECK_EQ(f.t50.written_count, 40u);
  CHECK_EQ(f.t50.written[39], 40u);
  f.t50.respond({});
  CHECK(f.run(send(*d, filled(f, 45), message::write_read(5, 40), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(c.transferred, 45u);
  CHECK_EQ(f.m.restarts, 1u);
  CHECK_EQ(f.m.violations, 0u);
}

TEST_CASE("bsc: a refused repeated START is nack_address after the bytes before it") {
  fixture f;
  no_read_target t;
  REQUIRE(f.m.connect(0x40, t));
  auto d = f.ctl.attach({address::seven(0x40), 100'000});
  REQUIRE(d.has_value());
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 3), message::write_read(2, 1), c)));
  CHECK_EQ(c.status.error(), error::nack_address);
  CHECK_EQ(c.transferred, 2u);
  CHECK_EQ(f.m.restarts, 1u);
}

TEST_CASE("bsc: the last byte before a repeated START refused is nack_data at that byte") {
  fixture f;
  auto d = f.ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  f.t50.nack_data_at = 2;
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 4), message::write_read(3, 1), c)));
  CHECK_EQ(c.status.error(), error::nack_data);
  CHECK_EQ(c.transferred, 2u);
  CHECK_EQ(f.t50.read_starts, 0u);
  // Refused mid-segment, before the repeated START was queued.
  f.t50.nack_data_at = 1;
  CHECK(f.run(send(*d, filled(f, 4), message::write_read(3, 1), c)));
  CHECK_EQ(c.status.error(), error::nack_data);
  CHECK_EQ(c.transferred, 1u);
}

TEST_CASE("bsc: a read before another segment and an over-long segment are unsupported") {
  fixture f;
  auto d = f.ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 2), message::read(1).then(i2c::segment_kind::write, 1), c)));
  CHECK_EQ(c.status.error(), error::unsupported);
  CHECK_EQ(c.buffer.size(), 2u);
  static std::byte big[70'000];
  lease l = lease::borrow(big);
  l.append(70'000);
  CHECK(f.run(send(*d, std::move(l), message::write(70'000), c)));
  CHECK_EQ(c.status.error(), error::unsupported);
  CHECK_EQ(f.m.transfers, 0u);
}

TEST_CASE("bsc: clock stretching inside the bound costs only time") {
  fixture f;
  slow_target t;
  REQUIRE(f.m.connect(0x40, t));
  auto d = f.ctl.attach({address::seven(0x40), 100'000});
  REQUIRE(d.has_value());
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 3), message::write_read(1, 2), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(static_cast<int>(c.buffer.bytes()[2]), 0x5a);
}

TEST_CASE("bsc: a stalled controller is timeout at the bound, stopped, and the bus works") {
  fixture f;
  auto d = f.ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  f.m.stall = true;
  const auto t0 = f.m.clock.t;
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 2), message::write(2), c)));
  CHECK_EQ(c.status.error(), error::timeout);
  CHECK_EQ(f.ctl.timeouts(), 1u);
  CHECK_EQ(f.m.aborts, 1u); // C = CLEAR with I2CEN off stopped it
  // Twice 29 clocks of 10 us (START, address, two bytes, STOP), the stretch bound and the
  // slack.
  CHECK_EQ((f.m.clock.t - t0).ns, (2 * 29 * 10'000) + time::milliseconds(27).ns);
  f.m.stall = false;
  CHECK(f.run(send(*d, filled(f, 1), message::write(1), c)));
  CHECK(c.status.has_value());
}

TEST_CASE("bsc: the cancel of a queued transfer makes poll() due") {
  fixture f;
  auto d = f.ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  io::cancel_source s;
  i2c::completion a, b;
  f.m.stall = true; // the one in flight ends only at its bound
  start_detached(send(*d, filled(f, 4), message::write(4), a));
  start_detached(send(*d, filled(f, 4), message::write(4), b, s.token()));
  f.ctl.poll();
  CHECK(f.ctl.next_due() > f.m.clock.t);
  s.request_cancel();
  CHECK(f.ctl.next_due() <= f.m.clock.t);
  f.ctl.poll();
  REQUIRE(!b.status);
  CHECK_EQ(b.status.error(), error::canceled);
  CHECK(f.ctl.next_due() > f.m.clock.t); // the one in flight goes on
  bcm2835::testing::settle(f.ctl, f.m);
}

TEST_CASE("bsc: a controller that finishes before every byte moved is fault") {
  fixture f;
  auto d = f.ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  f.m.fail_next = true;
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 2), message::read(2), c)));
  CHECK_EQ(c.status.error(), error::fault);
  CHECK_EQ(c.transferred, 0u);
}

TEST_CASE("bsc: a full queue refuses at once; an abandoned transfer keeps its lease") {
  bsc_model m;
  recorder t;
  m.connect(0x50, t);
  bcm2835::bsc<model_bus, bcm2835::testing::vclock, 2> ctl(m.s.bus(), m.clock, board);
  fixed_buffer_pool<64, 4> pool;
  auto d = ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  auto one = [&] {
    lease l = pool.try_acquire();
    l.append(1);
    return l;
  };
  i2c::completion c1, c2, c3;
  bcm2835::testing::done_hook h3;
  {
    auto t1 = send(*d, one(), message::write(1), c1);
    t1.handle().resume();
    start_detached(send(*d, one(), message::write(1), c2));
    start_detached(send(*d, one(), message::write(1), c3), &h3);
    CHECK(h3.done);
    CHECK_EQ(c3.status.error(), error::no_buffer_space);
    c3.buffer.reset();
    ctl.poll(); // the first is on the bus
  } // its task is destroyed: abandoned
  CHECK_EQ(ctl.table_stats().abandoned, 1u);
  CHECK_EQ(pool.available(), 2u);
  bcm2835::testing::settle(ctl, m);
  CHECK_EQ(ctl.in_flight(), 0u);
  CHECK(c2.status.has_value());
  c2.buffer.reset();
  CHECK_EQ(pool.available(), 4u);
  CHECK_EQ(t.stops, 2u);
}
