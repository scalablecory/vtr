// designware I²C: the DW_apb_i2c controller against decision 0088's contract suite over the
// register model (vtr/designware/testing/i2c_model.hpp), polled and interrupt-driven, and
// what the contract does not reach: the SCL counts, the block checked at start, transfers
// longer than the FIFOs, the interrupt mask, the abort sources and TX_FLUSH_CNT, a stretch
// within and past the bound, SCL held low for good, SDA held low (nine pulses and a STOP),
// a controller without recovery lines, and a dropped link.
#include <cstdio>
#include <vtr/designware/i2c.hpp>
#include <vtr/designware/testing/drive.hpp>
#include <vtr/designware/testing/i2c_model.hpp>
#include <vtr/i2c/testing/contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using designware::testing::drive;
using designware::testing::i2c_model;
using i2c::address;
using i2c::error;
using i2c::message;
using i2c::testing::recorder;

namespace {

constexpr auto no_error = static_cast<error>(0xff);

using model_lines = i2c_model::lines;
static_assert(designware::i2c_lines<model_lines>);

using model_bus = i2c_model::bus;
using ctl_t = designware::i2c_controller<model_bus, designware::testing::vclock, model_lines>;
using bare_t = designware::i2c_controller<model_bus, designware::testing::vclock>;

constexpr designware::i2c_config board{.clock_hz = 200'000'000, .max_hz = 400'000};

template <class C>
struct basic_fixture {
  explicit basic_fixture(bool irqs = false) : interrupts(irqs) {
    model.connect(0x50, t50);
    model.connect(0x51, t51);
    started = ctl.start().has_value();
  }
  fixed_buffer_pool<128, 16> pool;
  recorder t50, t51;
  i2c_model model;
  bool interrupts;
  C ctl = make();
  bool started = false;
  designware::testing::run_stats last{};

  C make() {
    designware::i2c_config c = board;
    c.interrupts = interrupts;
    if constexpr (C::has_lines)
      return C(model_bus(model), model.clock, c, model_lines{&model});
    else
      return C(model_bus(model), model.clock, c);
  }
  using controller_type = C;
  C& controller() { return ctl; }
  recorder& target() { return t50; }
  recorder& second() { return t51; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(ctl, model, std::move(t), interrupts, &last); }
  void inject(error e) {
    if (e == error::timeout)
      model.stall_next = true;
    else
      model.fail_next = true;
  }
};

struct fixture : basic_fixture<ctl_t> {
  using basic_fixture::basic_fixture;
  void lose_arbitration(std::uint32_t after) { model.lose_at = static_cast<int>(after); }
  void stretch_past_bound(std::uint32_t at) {
    model.stretch_at = static_cast<int>(at);
    model.stretch = time::milliseconds(30);
  }
  void stick_bus(bool recoverable) { model.set_sda_hold(recoverable ? 3 : -1); }
  void unstick_bus() { model.set_sda_hold(0); }
};
using bare_fixture = basic_fixture<bare_t>;

static_assert(i2c::controller<ctl_t>);
static_assert(i2c::device<ctl_t::device>);

lease filled(fixture& f, std::uint32_t n, std::uint8_t first = 1) {
  lease buf = f.buffer();
  auto s = buf.append(n);
  for (std::uint32_t i = 0; i < n; ++i)
    s[i] = static_cast<std::byte>(first + i);
  return buf;
}

template <class D>
task<void> send(D& d, lease buf, message m, i2c::completion& out, io::cancel_token token = {}) {
  out = co_await d.transfer(std::move(buf), m, token);
}

bool clean(const i2c_model& model) { return model.violations() == 0; }

// A target that answers reads with its index and takes any write.
class counting_target final : public i2c::sim::target {
public:
  bool start(bool) noexcept override { return true; }
  bool write(std::uint8_t b) noexcept override {
    if (written < sizeof(got))
      got[written] = b;
    ++written;
    return true;
  }
  std::uint8_t read(bool last) noexcept override {
    lasts += last ? 1u : 0u;
    return static_cast<std::uint8_t>(reads++);
  }
  std::uint8_t got[128]{};
  unsigned written = 0, reads = 0, lasts = 0;
};

// Holds SCL a fixed time after each byte.
class slow_target final : public i2c::sim::target {
public:
  bool start(bool) noexcept override { return true; }
  bool write(std::uint8_t) noexcept override { return true; }
  std::uint8_t read(bool) noexcept override { return 0x5a; }
  std::uint32_t stretch_ns() noexcept override { return 2'000'000; }
};

void run_contract(bool interrupts) {
  for (const char* name : i2c::testing::case_names) {
    fixture f(interrupts);
    REQUIRE(f.started);
    const auto r = i2c::testing::run_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  i2c contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                   r.expr);
    CHECK(r.ok());
    CHECK(clean(f.model));
    CHECK_EQ(f.model.widths, 0u);
  }
}

} // namespace

TEST_CASE("designware i2c: the controller passes the I2C contract, polled") { run_contract(false); }

TEST_CASE("designware i2c: the controller passes the I2C contract, interrupt-driven") {
  run_contract(true);
}

TEST_CASE("designware i2c: without recovery lines it passes what the contract asks of it") {
  for (const char* name : i2c::testing::case_names) {
    bare_fixture f;
    REQUIRE(f.started);
    const auto r = i2c::testing::run_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  i2c contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                   r.expr);
    CHECK(r.ok());
    CHECK(clean(f.model));
  }
}

// --- the block's set-up ---------------------------------------------------------------------

TEST_CASE("designware i2c: the SCL counts meet the mode's low and high times and the rate") {
  for (std::uint32_t c : {200'000'000u, 150'000'000u, 125'000'000u, 48'000'000u, 24'000'000u,
                          12'000'000u, 6'000'000u, 2'000'000u}) {
    for (std::uint32_t baud : {100'000u, 400'000u, 1'000'000u}) {
      const designware::i2c_timing t = designware::i2c_timing_for(c, baud);
      REQUIRE(t.ok);
      const double ns = 1e9 / c;
      const double low = (t.lcnt + 1) * ns, high = (t.hcnt + t.spklen + 7) * ns;
      CHECK(low >= (baud <= 100'000 ? 4'700 : baud <= 400'000 ? 1'300 : 500));
      CHECK(high >= (baud <= 100'000 ? 4'000 : baud <= 400'000 ? 600 : 260));
      CHECK(1e9 / (low + high) <= baud * 1.0001);
      CHECK(t.hz <= baud);
      CHECK(t.lcnt > t.spklen + 7u);
      CHECK(t.hcnt > t.spklen + 5u);
      CHECK(t.spklen * ns >= 50.0);
      CHECK(t.sda_hold <= t.lcnt - 2u);
      CHECK_EQ(t.fast, baud > 100'000);
    }
  }
  CHECK(designware::i2c_timing_for(150'000'000, 400'000).hz > 390'000); // and not much below
  CHECK(!designware::i2c_timing_for(150'000'000, 0).ok);
  CHECK(!designware::i2c_timing_for(0, 100'000).ok);
  CHECK(!designware::i2c_timing_for(150'000'000, 3'400'000).ok); // high speed is not supported
  CHECK(!designware::i2c_timing_for(150'000'000, 1'000).ok);     // LCNT past 16 bits
}

TEST_CASE("designware i2c: the abort sources and IC_COMP_PARAM_1 decode") {
  using designware::abort_cause;
  using designware::decode_abort;
  static_assert(decode_abort(1u).cause == abort_cause::address_nack);
  static_assert(decode_abort(1u << 3).cause == abort_cause::data_nack);
  static_assert(decode_abort(1u << 12).cause == abort_cause::arbitration_lost);
  static_assert(decode_abort(1u << 16).cause == abort_cause::user);
  static_assert(decode_abort(1u << 7).cause == abort_cause::other);
  static_assert(decode_abort(0).cause == abort_cause::other);
  static_assert(decode_abort((1u << 3) | (1u << 12)).cause == abort_cause::data_nack);
  static_assert(decode_abort((5u << 23) | 1u).flushed == 5);
  static_assert(decode_abort(0xffff'ffffu).flushed == 0x1ff);
  CHECK_EQ(designware::decode_comp_param_1(0x001f'1f0au).tx, 32u);
  CHECK_EQ(designware::decode_comp_param_1(0x000f'1f0au).rx, 32u);
  CHECK_EQ(designware::decode_comp_param_1(0x000f'1f0au).tx, 16u);
  CHECK_EQ(designware::decode_comp_param_1(0xffff'ffffu).tx, 0u);
  CHECK_EQ(designware::decode_comp_param_1(0x0000'1f00u).tx, 0u); // a depth of 1
}

TEST_CASE("designware i2c: start checks the block; attach waits for it") {
  i2c_model wrong(i2c_model::options{.comp_type = 0x4457'0141});
  ctl_t a(model_bus(wrong), wrong.clock, board, model_lines{&wrong});
  CHECK_EQ(a.attach({address::seven(0x50), 100'000}).error_or(no_error), error::fault);
  CHECK_EQ(a.start().error_or(no_error), error::fault);
  CHECK(!a.started());
  i2c_model gone;
  gone.gone = true;
  ctl_t b(model_bus(gone), gone.clock, board, model_lines{&gone});
  CHECK_EQ(b.start().error_or(no_error), error::fault);
  i2c_model shallow(i2c_model::options{.depth = 1}); // IC_COMP_PARAM_1 says no usable FIFO
  ctl_t s(model_bus(shallow), shallow.clock, board, model_lines{&shallow});
  CHECK_EQ(s.start().error_or(no_error), error::fault);
  i2c_model model;
  designware::i2c_config bad = board;
  bad.max_hz = 1'000'001;
  CHECK(!bad.valid());
  ctl_t c(model_bus(model), model.clock, bad, model_lines{&model});
  CHECK_EQ(c.start().error_or(no_error), error::invalid_argument);
  ctl_t d(model_bus(model), model.clock, board, model_lines{&model});
  REQUIRE(d.start().has_value());
  CHECK_EQ(d.fifo_depths().tx, 32u);
  CHECK_EQ(d.fifo_depths().rx, 32u);
  CHECK_EQ(model.intr_mask, 0u);
  CHECK(!model.enabled());
  CHECK(clean(model));
}

TEST_CASE("designware i2c: a block that does not tell its FIFO depth runs with the config's") {
  i2c_model silent(i2c_model::options{.depth = 16, .tells_depth = false});
  counting_target memory;
  silent.connect(0x50, memory);
  ctl_t unknown(model_bus(silent), silent.clock, board, model_lines{&silent});
  CHECK_EQ(unknown.start().error_or(no_error), error::fault);

  designware::i2c_config told = board;
  told.fifo_depth = 16;
  ctl_t ctl(model_bus(silent), silent.clock, told, model_lines{&silent});
  REQUIRE(ctl.start().has_value());
  CHECK_EQ(ctl.fifo_depths().tx, 16u);
  CHECK_EQ(ctl.fifo_depths().rx, 16u);
  auto device = ctl.attach({address::seven(0x50), 400'000});
  REQUIRE(device.has_value());
  fixed_buffer_pool<128, 1> pool;
  lease buf = pool.try_acquire();
  (void)buf.append(101);
  i2c::completion done;
  REQUIRE(drive(ctl, silent, send(*device, std::move(buf), message::write_read(1, 100), done)));
  CHECK(done.status.has_value());
  CHECK_EQ(done.transferred, 101u);
  CHECK_EQ(silent.max_tx_level, 16u); // a full FIFO, and none written past it
  CHECK(clean(silent));

  i2c_model telling; // 32 entries, and says so
  ctl_t believes(model_bus(telling), telling.clock, told, model_lines{&telling});
  REQUIRE(believes.start().has_value());
  CHECK_EQ(believes.fifo_depths().tx, 32u);
  told.fifo_depth = 1;
  CHECK(!told.valid());
  told.fifo_depth = 257;
  CHECK(!told.valid());
}

TEST_CASE("designware i2c: start during a transfer is refused and the transfer completes") {
  fixture f;
  auto d = f.ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  i2c::completion running, after;
  start_detached(send(*d, filled(f, 3), message::write(3), running));
  CHECK_EQ(f.ctl.start().error_or(no_error), error::in_use); // queued
  f.ctl.poll();
  CHECK_EQ(f.ctl.start().error_or(no_error), error::in_use); // on the bus
  CHECK(f.ctl.started());
  CHECK(f.model.enabled());
  CHECK(f.run(send(*d, filled(f, 1, 9), message::write(1), after)));
  CHECK(running.status.has_value());
  CHECK(after.status.has_value());
  CHECK(f.t50.got({1, 2, 3, 9}));
  CHECK(f.ctl.start().has_value()); // nothing in flight
  CHECK(clean(f.model));
}

TEST_CASE("designware i2c: after a refused restart a bound device's transfers fail at once") {
  fixture f;
  auto d = f.ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  f.model.gone = true;
  CHECK_EQ(f.ctl.start().error_or(no_error), error::fault);
  CHECK(!f.ctl.started());
  f.model.gone = false;
  const time::instant before = f.model.clock.at;
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 2), message::write(2), c)));
  CHECK_EQ(c.status.error_or(no_error), error::fault);
  CHECK_EQ(c.buffer.size(), 2u);
  CHECK(f.model.clock.at == before);
  REQUIRE(f.ctl.start().has_value());
  CHECK(f.run(send(*d, filled(f, 2), message::write(2), c)));
  CHECK(c.status.has_value());
  CHECK(f.t50.got({1, 2}));
}

TEST_CASE(
    "designware i2c: attach refuses 10-bit, a rate the counts cannot reach, and a full table") {
  fixture f;
  CHECK_EQ(f.ctl.attach({address::ten(0x123), 100'000}).error_or(no_error), error::unsupported);
  CHECK_EQ(f.ctl.attach({address::seven(0x50), 1'000}).error_or(no_error), error::unsupported);
  auto fast = f.ctl.attach({address::seven(0x50), 1'000'000}); // the board caps it at 400 kHz
  REQUIRE(fast.has_value());
  CHECK(fast->clock_hz() <= 400'000u);
  CHECK(fast->clock_hz() > 390'000u);
  ctl_t::device held[7];
  for (std::uint8_t i = 0; i < 7; ++i) {
    auto d = f.ctl.attach({address::seven(static_cast<std::uint8_t>(0x10 + i)), 100'000});
    REQUIRE(d.has_value());
    held[i] = std::move(*d);
  }
  CHECK_EQ(f.ctl.attach({address::seven(0x20), 100'000}).error_or(no_error),
           error::no_buffer_space);
}

TEST_CASE("designware i2c: IC_CON and the counts are written disabled, once for a rate") {
  fixture f;
  auto slow = f.ctl.attach({address::seven(0x50), 100'000});
  auto fast = f.ctl.attach({address::seven(0x51), 400'000});
  REQUIRE(slow.has_value());
  REQUIRE(fast.has_value());
  i2c::completion c;
  CHECK(f.run(send(*slow, filled(f, 1), message::write(1), c)));
  CHECK(c.status.has_value());
  const designware::i2c_timing ts = designware::i2c_timing_for(200'000'000, 100'000);
  CHECK_EQ(f.model.con, 0x363u); // master, standard, RESTART_EN, slave off, TX_EMPTY_CTRL, hold
  CHECK_EQ(f.model.ss_hcnt, std::uint32_t{ts.hcnt});
  CHECK_EQ(f.model.ss_lcnt, std::uint32_t{ts.lcnt});
  CHECK_EQ(f.model.spklen, std::uint32_t{ts.spklen});
  CHECK_EQ(f.model.tar, 0x50u);
  const auto writes = f.model.config_writes;
  CHECK(f.run(send(*slow, filled(f, 1), message::write(1), c)));
  CHECK_EQ(f.model.config_writes, writes + 1); // IC_TAR alone
  CHECK(f.run(send(*fast, filled(f, 1), message::write(1), c)));
  CHECK_EQ(f.model.con, 0x365u); // fast
  CHECK_EQ(f.model.tar, 0x51u);
  const designware::i2c_timing tf = designware::i2c_timing_for(200'000'000, 400'000);
  CHECK_EQ(f.model.fs_hcnt, std::uint32_t{tf.hcnt});
  CHECK_EQ(f.model.fs_lcnt, std::uint32_t{tf.lcnt});
  CHECK(f.model.hz() <= 400'000u);
  CHECK_EQ(f.model.config_live, 0u);
}

// --- transfers ------------------------------------------------------------------------------

TEST_CASE("designware i2c: a write and a read longer than the FIFOs, polled and by interrupt") {
  for (const bool irqs : {false, true}) {
    fixture f(irqs);
    counting_target big;
    f.model.connect(0x40, big);
    auto d = f.ctl.attach({address::seven(0x40), 400'000});
    REQUIRE(d.has_value());
    i2c::completion c;
    CHECK(f.run(send(*d, filled(f, 100), message::write(100), c)));
    CHECK(c.status.has_value());
    CHECK_EQ(c.transferred, 100u);
    CHECK_EQ(big.written, 100u);
    CHECK_EQ(big.got[99], std::uint8_t{100});
    lease buf = f.buffer();
    (void)buf.append(120);
    CHECK(f.run(send(*d, std::move(buf), message::read(120), c)));
    CHECK(c.status.has_value());
    CHECK_EQ(c.transferred, 120u);
    CHECK_EQ(c.buffer.bytes()[0], std::byte{0});
    CHECK_EQ(c.buffer.bytes()[119], std::byte{119});
    CHECK_EQ(big.lasts, 1u);            // only the last read byte not acknowledged
    CHECK(f.model.max_rx_level <= 32u); // never more reads outstanding than the FIFO holds
    CHECK(clean(f.model));
    CHECK_EQ(f.model.intr_mask, 0u); // idle: nothing can interrupt
    CHECK(!f.model.irq());
    if (irqs) {
      CHECK(f.last.irq_polls > 0u);
      CHECK(f.last.irq_polls < 40u); // a FIFO's worth a wake, not a byte's
      CHECK_EQ(f.last.idle_irqs, 0u);
    }
  }
}

TEST_CASE("designware i2c: a probe is one read with STOP whose byte is dropped") {
  fixture f;
  counting_target t;
  f.model.connect(0x40, t);
  auto d = f.ctl.attach({address::seven(0x40), 100'000});
  REQUIRE(d.has_value());
  i2c::completion c;
  CHECK(f.run(send(*d, f.buffer(), message::probe(), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(c.transferred, 0u);
  CHECK_EQ(t.reads, 1u);
  CHECK_EQ(t.lasts, 1u);
  CHECK_EQ(c.buffer.size(), 0u);
}

namespace {
// Takes writes, refuses a read START.
class no_read_target final : public i2c::sim::target {
public:
  bool start(bool read) noexcept override { return !read; }
  bool write(std::uint8_t) noexcept override { return true; }
  std::uint8_t read(bool) noexcept override { return 0; }
};
} // namespace

TEST_CASE("designware i2c: an address refused after a repeated START counts the bytes before") {
  fixture f;
  no_read_target t;
  f.model.connect(0x40, t);
  auto d = f.ctl.attach({address::seven(0x40), 100'000});
  REQUIRE(d.has_value());
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 3), message::write_read(1, 2), c)));
  CHECK_EQ(c.status.error_or(no_error), error::nack_address);
  CHECK_EQ(c.transferred, 1u);
  CHECK(clean(f.model));
}

TEST_CASE("designware i2c: TX_FLUSH_CNT places a refused byte past the first FIFO's worth") {
  fixture f;
  f.t50.nack_data_at = 40;
  auto d = f.ctl.attach({address::seven(0x50), 400'000});
  REQUIRE(d.has_value());
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 60), message::write(60), c)));
  CHECK_EQ(c.status.error_or(no_error), error::nack_data);
  CHECK_EQ(c.transferred, 40u);
  CHECK(clean(f.model));
}

TEST_CASE("designware i2c: a target stretching within the bound only adds time") {
  fixture f;
  slow_target t;
  f.model.connect(0x40, t);
  auto d = f.ctl.attach({address::seven(0x40), 400'000});
  REQUIRE(d.has_value());
  i2c::completion c;
  const time::instant t0 = f.model.clock.at;
  CHECK(f.run(send(*d, filled(f, 4), message::write(4), c)));
  CHECK(c.status.has_value());
  CHECK(f.model.clock.at - t0 >= time::milliseconds(8));
  CHECK_EQ(f.ctl.stats().stretch_timeouts, 0u);
}

// --- a stuck bus ----------------------------------------------------------------------------

TEST_CASE("designware i2c: SDA held for good: nine pulses, bus_stuck, nothing sent") {
  fixture f;
  auto d = f.ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  f.model.set_sda_hold(-1);
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 2), message::write(2), c)));
  CHECK_EQ(c.status.error_or(no_error), error::bus_stuck);
  CHECK_EQ(c.transferred, 0u);
  CHECK_EQ(f.model.scl_pulses, 9u); // and no STOP: SDA never came up
  CHECK_EQ(f.t50.starts, 0u);
  CHECK_EQ(f.ctl.stats().stuck, 1u);
  CHECK(!f.ctl.lines().taken); // given back to the block
  f.model.set_sda_hold(0);
  CHECK(f.run(send(*d, filled(f, 2), message::write(2), c)));
  CHECK(c.status.has_value());
  CHECK(clean(f.model));
}

TEST_CASE("designware i2c: SDA held for three pulses: freed with a STOP, the transaction again") {
  fixture f;
  auto d = f.ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  f.model.set_sda_hold(3);
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 2), message::write(2), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(f.model.scl_pulses, 4u); // three to free SDA, the STOP's
  CHECK_EQ(f.model.external_stops, 1u);
  CHECK_EQ(f.ctl.stats().retries, 1u);
  CHECK_EQ(f.ctl.stats().recoveries, 1u);
  CHECK(f.t50.got({1, 2}));
}

TEST_CASE("designware i2c: an arbitration loss on an idle bus clocks nothing") {
  fixture f;
  auto d = f.ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  f.model.lose_at = 0;
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 2), message::write(2), c)));
  CHECK_EQ(c.status.error_or(no_error), error::arbitration_lost);
  CHECK_EQ(c.transferred, 0u);
  CHECK_EQ(f.model.scl_pulses, 0u);
  CHECK_EQ(f.ctl.stats().recoveries, 0u);
  CHECK_EQ(f.ctl.lines().takes, 1u);
}

TEST_CASE("designware i2c: SCL held past the ABORT's bound: disabled by force, then bus_stuck") {
  fixture f;
  auto d = f.ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  f.model.stretch_at = 1;
  f.model.stretch = time::seconds(10);
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 3), message::write(3), c)));
  CHECK_EQ(c.status.error_or(no_error), error::clock_stretch_timeout);
  CHECK_EQ(f.ctl.stats().forced_disables, 1u);
  CHECK(f.model.clock.at < time::instant{} + time::milliseconds(100)); // bounded, not 10 s
  // The block cannot disable while the target holds SCL: the lines cannot free it.
  CHECK(f.run(send(*d, filled(f, 1), message::write(1), c)));
  CHECK_EQ(c.status.error_or(no_error), error::bus_stuck);
  CHECK_EQ(c.transferred, 0u);
  CHECK(f.model.clock.at < time::instant{} + time::seconds(1));
  // The target lets go: the next transaction works.
  f.model.advance_to(time::instant{} + time::seconds(11));
  CHECK(f.run(send(*d, filled(f, 1), message::write(1), c)));
  CHECK(c.status.has_value());
  CHECK(clean(f.model));
}

TEST_CASE("designware i2c: without lines a stuck SDA is arbitration_lost and a stall timeout") {
  bare_fixture f;
  auto d = f.ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  f.model.set_sda_hold(-1);
  i2c::completion c;
  CHECK(f.run(send(*d, f.buffer(), message::probe(), c)));
  CHECK_EQ(c.status.error_or(no_error), error::arbitration_lost);
  f.model.set_sda_hold(0);
  f.model.stretch_at = 0;
  f.model.stretch = time::milliseconds(30);
  CHECK(f.run(send(*d, f.buffer(), message::probe(), c)));
  CHECK_EQ(c.status.error_or(no_error), error::timeout); // SCL cannot be read
  CHECK(f.run(send(*d, f.buffer(), message::probe(), c)));
  CHECK(c.status.has_value());
}

TEST_CASE("designware i2c: the cancel of a queued transfer makes poll() due") {
  fixture f(true);
  auto d = f.ctl.attach({.address = {0x50}, .max_hz = 100'000});
  REQUIRE(d.has_value());
  io::cancel_source source;
  i2c::completion a, b, c;
  f.model.stall_next = true; // the one in flight ends only at its bound
  start_detached(send(*d, filled(f, 4), message::write(4), a));
  start_detached(send(*d, filled(f, 4), message::write(4), b, source.token()));
  f.ctl.poll();
  CHECK(f.ctl.next_due() > f.model.clock.at);
  source.request_cancel();
  CHECK(f.ctl.next_due() <= f.model.clock.at);
  f.ctl.poll();
  REQUIRE(!b.status.has_value());
  CHECK_EQ(b.status.error(), error::canceled);
  CHECK(f.ctl.next_due() > f.model.clock.at); // the one in flight goes on
  CHECK(f.run(send(*d, filled(f, 1), message::write(1), c)));
  CHECK_EQ(a.status.error_or(no_error), error::timeout);
}

TEST_CASE("designware i2c: a dropped link is fault, bounded, and counted") {
  fixture f;
  auto d = f.ctl.attach({address::seven(0x50), 100'000});
  REQUIRE(d.has_value());
  f.model.gone = true;
  i2c::completion c;
  CHECK(f.run(send(*d, filled(f, 2), message::write(2), c)));
  CHECK_EQ(c.status.error_or(no_error), error::fault);
  CHECK(f.ctl.stats().gone > 0u);
  CHECK(!c.buffer.empty());
}
