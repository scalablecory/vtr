// designware SSI: the DW_apb_ssi controller against decision 0088's contract suite over the
// register model (vtr/designware/testing/ssi_model.hpp), on native and on GPIO chip selects,
// polled and interrupt-driven; and what the contract does not reach: the FIFO and word-size
// probes, the divider and CTRLR0 for each mode, attach's refusals, a native select's one
// burst, transfers longer than the FIFO with the FIFO running dry, the select's setup, hold
// and idle times, word sizes from 4 to 32 bits, the interrupt mask, and a dropped link.
#include <cstdio>
#include <vtr/designware/ssi.hpp>
#include <vtr/designware/testing/drive.hpp>
#include <vtr/designware/testing/ssi_model.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/spi/testing/contract.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using designware::testing::drive;
using designware::testing::ssi_model;
using spi::error;
using spi::message;
using spi::testing::recorder;

namespace {

constexpr auto no_error = static_cast<error>(0xff);

// GPIO chip selects over the model.
struct model_selects {
  ssi_model* model = nullptr;
  std::uint32_t lines = 2;
  [[nodiscard]] std::uint32_t count() const noexcept { return lines; }
  void drive(std::uint32_t i, bool level) noexcept { model->drive_cs(i, level); }
};
static_assert(designware::ssi_chip_selects<model_selects>);

using model_bus = ssi_model::bus;
using vclock = designware::testing::vclock;
using native_t = designware::ssi_controller<model_bus, vclock>;
using gpio_t = designware::ssi_controller<model_bus, vclock, model_selects>;

static_assert(spi::controller<native_t>);
static_assert(spi::controller<gpio_t>);

template <class C>
struct fixture {
  explicit fixture(bool irqs = false, const ssi_model::options& o = {})
      : model(o), interrupts(irqs), ctl(make()) {
    if constexpr (gpio) {
      model.connect_gpio(0, t0);
      model.connect_gpio(1, t1);
    } else {
      model.connect_native(0, t0);
      model.connect_native(1, t1);
    }
    started = ctl.start().has_value();
  }
  static constexpr bool gpio = !std::is_same_v<C, native_t>;
  fixed_buffer_pool<512, 16> pool;
  recorder t0, t1;
  ssi_model model;
  bool interrupts;
  C ctl;
  bool started = false;
  designware::testing::run_stats last{};

  C make() {
    designware::ssi_config c{.clock_hz = 200'000'000, .native_selects = gpio ? 0u : 2u};
    c.interrupts = interrupts;
    if constexpr (gpio)
      return C(model_bus(model), model.clock, c, model_selects{&model});
    else
      return C(model_bus(model), model.clock, c);
  }
  using controller_type = C;
  C& controller() { return ctl; }
  recorder& target(std::uint32_t cs) { return cs == 0 ? t0 : t1; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(ctl, model, std::move(t), interrupts, &last); }
  void inject(error e, std::uint32_t after) {
    if (e == error::timeout)
      model.stall_after = static_cast<int>(after);
    else
      model.overrun_after = static_cast<int>(after);
  }
};

template <class C>
void run_contract(bool interrupts) {
  for (const char* name : spi::testing::case_names) {
    fixture<C> f(interrupts);
    REQUIRE(f.started);
    const auto r = spi::testing::run_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  spi contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                   r.expr);
    CHECK(r.ok());
    CHECK_EQ(f.model.violations(), 0u);
  }
}

template <class C>
lease filled(fixture<C>& f, std::uint32_t n) {
  lease buf = f.buffer();
  auto s = buf.append(n);
  for (std::uint32_t i = 0; i < n; ++i)
    s[i] = static_cast<std::byte>(i * 7 + 1);
  return buf;
}

template <class D>
task<void> send(D& d, lease buf, message m, spi::completion& out, io::cancel_token token = {}) {
  out = co_await d.transfer(std::move(buf), m, token);
}

// Answers each word with its complement and keeps the count.
class echo_target final : public spi::sim::target {
public:
  void select(const spi::device_config& c, std::uint32_t) noexcept override {
    ++selects;
    config = c;
  }
  std::uint32_t exchange(std::uint32_t mosi) noexcept override {
    if (words < sizeof(got) / sizeof(got[0]))
      got[words] = mosi;
    ++words;
    return ~mosi;
  }
  void deselect() noexcept override { ++deselects; }
  std::uint32_t got[512]{};
  unsigned words = 0, selects = 0, deselects = 0;
  spi::device_config config{};
};

} // namespace

TEST_CASE("designware ssi: native selects pass the SPI contract, polled") {
  run_contract<native_t>(false);
}
TEST_CASE("designware ssi: native selects pass the SPI contract, interrupt-driven") {
  run_contract<native_t>(true);
}
TEST_CASE("designware ssi: GPIO selects pass the SPI contract, polled") {
  run_contract<gpio_t>(false);
}
TEST_CASE("designware ssi: GPIO selects pass the SPI contract, interrupt-driven") {
  run_contract<gpio_t>(true);
}

// --- set-up ---------------------------------------------------------------------------------

TEST_CASE("designware ssi: start finds the FIFO depths and the word-size field") {
  {
    fixture<native_t> f(false, {.tx_depth = 64, .rx_depth = 16, .dfs32 = false});
    REQUIRE(f.started);
    CHECK_EQ(f.ctl.tx_depth(), 64u);
    CHECK_EQ(f.ctl.rx_depth(), 16u);
    CHECK_EQ(f.ctl.max_word_bits(), 16u);
    CHECK_EQ(f.model.txftlr, 0u);
    CHECK_EQ(f.model.rxftlr, 0u);
    spi::device_config c{.chip_select = 0, .word_bits = 17, .max_hz = 1'000'000};
    CHECK_EQ(f.ctl.attach(c).error_or(no_error), error::unsupported);
  }
  {
    fixture<native_t> f(false, {.tx_depth = 256, .rx_depth = 2});
    REQUIRE(f.started);
    CHECK_EQ(f.ctl.tx_depth(), 256u);
    CHECK_EQ(f.ctl.rx_depth(), 2u);
    CHECK_EQ(f.ctl.max_word_bits(), 32u);
  }
  ssi_model gone;
  gone.gone = true;
  native_t g(model_bus(gone), gone.clock, {.clock_hz = 200'000'000, .native_selects = 2});
  CHECK_EQ(g.attach({.chip_select = 0, .max_hz = 1'000'000}).error_or(no_error), error::fault);
  CHECK_EQ(g.start().error_or(no_error), error::fault);
  ssi_model model;
  native_t bad(model_bus(model), model.clock, {.clock_hz = 0});
  CHECK_EQ(bad.start().error_or(no_error), error::invalid_argument);
  CHECK(!designware::ssi_config{.clock_hz = 1, .native_selects = 17}.valid());
}

TEST_CASE("designware ssi: start during a transfer is refused and the transfer completes") {
  fixture<gpio_t> f;
  echo_target t;
  f.model.connect_gpio(0, t);
  auto d = f.ctl.attach({.chip_select = 0, .max_hz = 1'000'000});
  REQUIRE(d.has_value());
  spi::completion running, after;
  start_detached(send(*d, filled(f, 4), message::write(4), running));
  CHECK_EQ(f.ctl.start().error_or(no_error), error::in_use); // queued
  f.ctl.poll();
  CHECK_EQ(f.ctl.start().error_or(no_error), error::in_use); // on the wire
  CHECK(f.ctl.started());
  CHECK(f.run(send(*d, filled(f, 1), message::write(1), after)));
  CHECK(running.status.has_value());
  CHECK(after.status.has_value());
  CHECK_EQ(t.words, 5u);
  CHECK_EQ(t.got[3], 3u * 7 + 1);
  CHECK(f.ctl.start().has_value()); // nothing in flight
  CHECK_EQ(f.model.violations(), 0u);
}

TEST_CASE("designware ssi: after a refused restart a bound device's transfers fail at once") {
  fixture<gpio_t> f;
  auto d = f.ctl.attach({.chip_select = 0, .max_hz = 1'000'000});
  REQUIRE(d.has_value());
  f.model.gone = true;
  CHECK_EQ(f.ctl.start().error_or(no_error), error::fault);
  CHECK(!f.ctl.started());
  f.model.gone = false;
  const time::instant before = f.model.clock.at;
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 4), message::write(4), c)));
  CHECK_EQ(c.status.error_or(no_error), error::fault);
  CHECK_EQ(c.buffer.size(), 4u);
  CHECK(f.model.clock.at == before);
  REQUIRE(f.ctl.start().has_value());
  CHECK(f.run(send(*d, filled(f, 4), message::write(4), c)));
  CHECK(c.status.has_value());
}

TEST_CASE("designware ssi: the divider is the smallest even one at or below the device's rate") {
  static_assert(designware::ssi_divider(200'000'000, 1'000'000) == 200);
  CHECK_EQ(designware::ssi_divider(200'000'000, 3'000'000), 68u); // 67 is odd: up
  static_assert(designware::ssi_divider(200'000'000, 200'000'000) == 2);
  CHECK_EQ(designware::ssi_divider(200'000'000, 3'052), 65532u); // 65531 is odd: up
  static_assert(designware::ssi_divider(65534, 1) == 65534);
  static_assert(designware::ssi_divider(200'000'000, 3'051) == 0); // slower than SCKDV goes
  static_assert(designware::ssi_divider(0, 1) == 0);
  fixture<native_t> f;
  auto d = f.ctl.attach({.chip_select = 0, .max_hz = 3'000'000});
  REQUIRE(d.has_value());
  CHECK_EQ(d->clock_hz(), 200'000'000u / 68);
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 1), message::write(1), c)));
  CHECK_EQ(f.model.baudr, 68u);
  CHECK_EQ(f.ctl.attach({.chip_select = 1, .max_hz = 3'000}).error_or(no_error),
           error::unsupported);
}

TEST_CASE("designware ssi: CTRLR0 carries each mode and word size, written disabled") {
  fixture<native_t> f;
  for (const spi::mode md :
       {spi::mode::mode0, spi::mode::mode1, spi::mode::mode2, spi::mode::mode3}) {
    auto d = f.ctl.attach({.chip_select = 0, .mode = md, .word_bits = 12, .max_hz = 1'000'000});
    REQUIRE(d.has_value());
    spi::completion c;
    CHECK(f.run(send(*d, filled(f, 2), message::write(2), c)));
    CHECK(c.status.has_value());
    const std::uint32_t expect =
        11u << 16 | (spi::cpha(md) ? 1u << 6 : 0u) | (spi::cpol(md) ? 1u << 7 : 0u);
    CHECK_EQ(f.model.ctrlr0, expect);
  }
  CHECK_EQ(f.model.config_live, 0u);
}

TEST_CASE(
    "designware ssi: a native select holds through a burst on a block that resets SSTE to 1") {
  for (const spi::mode md :
       {spi::mode::mode0, spi::mode::mode1, spi::mode::mode2, spi::mode::mode3}) {
    fixture<native_t> f(false, {.sste = true});
    auto d = f.ctl.attach({.chip_select = 0, .mode = md, .max_hz = 1'000'000});
    REQUIRE(d.has_value());
    spi::completion c;
    CHECK(f.run(send(*d, filled(f, 4), message::write(4), c)));
    CHECK(c.status.has_value());
    CHECK_EQ(f.t0.words, 4u);
    CHECK_EQ(f.t0.selects, 1u);
    // The model does have the bit: set by hand, it splits the same burst where SCPH is 0.
    using namespace designware::ssi_regs;
    const std::uint32_t mode_word = f.model.ctrlr0;
    f.model.write(ssienr, 0);
    f.model.write(ctrlr0, mode_word | ctrlr0_sste);
    f.model.write(ssienr, 1);
    for (std::uint32_t i = 0; i < 4; ++i)
      f.model.write(dr0, i);
    f.model.write(ser, 1);
    f.model.advance_to(f.model.clock.at + time::milliseconds(1));
    CHECK_EQ(f.t0.words, 8u);
    CHECK_EQ(f.t0.selects, spi::cpha(md) ? 2u : 5u);
    CHECK_EQ(f.model.violations(), 0u);
  }
}

TEST_CASE("designware ssi: attach refuses what the block cannot do") {
  fixture<native_t> f;
  using spi::device_config;
  CHECK_EQ(f.ctl.attach({.chip_select = 2, .max_hz = 1'000'000}).error_or(no_error),
           error::invalid_argument);
  CHECK_EQ(f.ctl.attach({.chip_select = 0, .order = spi::bit_order::lsb_first, .max_hz = 1'000'000})
               .error_or(no_error),
           error::unsupported);
  CHECK_EQ(f.ctl.attach({.chip_select = 0, .duplex = spi::duplex::half, .max_hz = 1'000'000})
               .error_or(no_error),
           error::unsupported);
  CHECK_EQ(f.ctl.attach({.chip_select = 0, .word_bits = 3, .max_hz = 1'000'000}).error_or(no_error),
           error::unsupported);
  CHECK_EQ(
      f.ctl.attach({.chip_select = 0, .cs = spi::cs_polarity::active_high, .max_hz = 1'000'000})
          .error_or(no_error),
      error::unsupported);
  // Half a 1 MHz clock is 500 ns: more setup or hold needs a GPIO select.
  CHECK_EQ(
      f.ctl.attach({.chip_select = 0, .max_hz = 1'000'000, .cs_setup_ns = 501}).error_or(no_error),
      error::unsupported);
  CHECK_EQ(
      f.ctl.attach({.chip_select = 0, .max_hz = 1'000'000, .cs_hold_ns = 501}).error_or(no_error),
      error::unsupported);
  CHECK(f.ctl.attach({.chip_select = 0, .word_bits = 4, .max_hz = 1'000'000}).has_value());
  CHECK(f.ctl.attach({.chip_select = 0, .word_bits = 32, .max_hz = 1'000'000}).has_value());
  fixture<gpio_t> g;
  CHECK(g.ctl
            .attach({.chip_select = 1,
                     .cs = spi::cs_polarity::active_high,
                     .max_hz = 1'000'000,
                     .cs_setup_ns = 5'000})
            .has_value());
  CHECK_EQ(g.ctl.attach({.chip_select = 2, .max_hz = 1'000'000}).error_or(no_error),
           error::invalid_argument);
}

// --- native selects -------------------------------------------------------------------------

TEST_CASE("designware ssi: a native select moves a FIFO's worth in one burst, more is refused") {
  for (const bool irqs : {false, true}) {
    fixture<native_t> f(irqs);
    echo_target t;
    f.model.connect_native(0, t);
    auto d = f.ctl.attach({.chip_select = 0, .max_hz = 10'000'000});
    REQUIRE(d.has_value());
    spi::completion c;
    CHECK(f.run(send(*d, filled(f, 32), message::exchange(32), c)));
    CHECK(c.status.has_value());
    CHECK_EQ(t.selects, 1u); // SER set after the FIFO was full: no gap, one select
    CHECK_EQ(t.deselects, 1u);
    CHECK_EQ(t.words, 32u);
    CHECK_EQ(c.buffer.bytes()[31],
             static_cast<std::byte>(static_cast<std::uint8_t>(~(31u * 7 + 1))));
    const auto words = f.model.words;
    CHECK(f.run(send(*d, filled(f, 33), message::write(33), c)));
    CHECK_EQ(c.status.error_or(no_error), error::unsupported);
    CHECK_EQ(c.transferred, 0u);
    CHECK_EQ(c.buffer.size(), 33u);
    CHECK_EQ(f.model.words, words);
    CHECK_EQ(f.model.violations(), 0u);
  }
}

// --- GPIO selects ---------------------------------------------------------------------------

TEST_CASE("designware ssi: a GPIO select carries a transfer longer than the FIFO, polled and "
          "by interrupt") {
  for (const bool irqs : {false, true}) {
    fixture<gpio_t> f(irqs);
    echo_target t;
    f.model.connect_gpio(0, t);
    auto d = f.ctl.attach({.chip_select = 0, .word_bits = 16, .max_hz = 20'000'000});
    REQUIRE(d.has_value());
    spi::completion c;
    CHECK(f.run(send(*d, filled(f, 400), message::write_read(100, 300), c)));
    CHECK(c.status.has_value());
    CHECK_EQ(c.transferred, 400u);
    CHECK_EQ(t.selects, 1u);
    CHECK_EQ(t.words, 200u);
    CHECK_EQ(t.got[0], 0x0801u);                      // bytes 1 and 8, little-endian
    CHECK_EQ(t.got[199], 0u);                         // the fill word during the read
    CHECK_EQ(c.buffer.bytes()[100], std::byte{0xff}); // ~0 back, the low byte
    CHECK(f.model.max_rx_level <= 32u);
    CHECK_EQ(f.model.violations(), 0u);
    CHECK_EQ(f.model.imr, 0u); // idle: masked
    CHECK(!f.model.irq());
    if (irqs) {
      CHECK(f.last.irq_polls > 0u);
      CHECK(f.last.irq_polls < 40u); // half a FIFO a wake, not a word
      CHECK_EQ(f.last.idle_irqs, 0u);
    }
  }
}

TEST_CASE("designware ssi: FIFOs of different depths: TX room and RX room both bound the feed") {
  for (const auto& o : {ssi_model::options{.tx_depth = 16, .rx_depth = 64},
                        ssi_model::options{.tx_depth = 64, .rx_depth = 16}}) {
    fixture<gpio_t> f(false, o);
    REQUIRE(f.started);
    echo_target t;
    f.model.connect_gpio(0, t);
    auto d = f.ctl.attach({.chip_select = 0, .max_hz = 20'000'000});
    REQUIRE(d.has_value());
    spi::completion c;
    designware::testing::done_hook hook;
    start_detached(send(*d, filled(f, 300), message::exchange(300), c), &hook);
    // A late host: each poll comes after the FIFOs have long gone quiet.
    for (int i = 0; i < 100 && !hook.done; ++i) {
      f.ctl.poll();
      f.model.advance_to(f.model.clock.at + time::microseconds(100));
    }
    CHECK(hook.done);
    CHECK(c.status.has_value());
    // A prompt host: polled at every word, so the TX FIFO is part full at each feed.
    CHECK(f.run(send(*d, filled(f, 300), message::exchange(300), c)));
    CHECK(c.status.has_value());
    CHECK_EQ(t.words, 600u);
    CHECK(f.model.max_tx_level <= o.tx_depth);
    CHECK(f.model.max_rx_level <= o.rx_depth);
    CHECK_EQ(f.model.violations(), 0u);
  }
}

TEST_CASE("designware ssi: a FIFO that runs dry keeps the GPIO select asserted") {
  fixture<gpio_t> f;
  echo_target t;
  f.model.connect_gpio(0, t);
  auto d = f.ctl.attach({.chip_select = 0, .max_hz = 50'000'000});
  REQUIRE(d.has_value());
  spi::completion c;
  designware::testing::done_hook hook;
  start_detached(send(*d, filled(f, 100), message::write(100), c), &hook);
  // A late host: each poll comes long after the FIFO emptied.
  for (int i = 0; i < 50 && !hook.done; ++i) {
    f.ctl.poll();
    f.model.advance_to(f.model.clock.at + time::microseconds(100));
  }
  CHECK(hook.done);
  CHECK(c.status.has_value());
  CHECK_EQ(t.selects, 1u);
  CHECK_EQ(t.words, 100u);
  CHECK_EQ(f.model.violations(), 0u);
}

TEST_CASE("designware ssi: a GPIO select keeps its setup, hold and idle times") {
  fixture<gpio_t> f;
  auto d = f.ctl.attach({.chip_select = 0,
                         .max_hz = 1'000'000,
                         .cs_setup_ns = 3'000,
                         .cs_hold_ns = 7'000,
                         .cs_idle_ns = 20'000});
  REQUIRE(d.has_value());
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 2), message::write(2), c)));
  CHECK(c.status.has_value());
  CHECK(f.model.first_word_at - f.model.selected_at >= time::nanoseconds(3'000));
  CHECK(f.model.deselected_at - f.model.last_word_at >= time::nanoseconds(7'000));
  const time::instant released = f.model.deselected_at;
  CHECK(f.run(send(*d, filled(f, 1), message::write(1), c)));
  CHECK(f.model.selected_at - released >= time::nanoseconds(20'000));
  CHECK_EQ(f.model.violations(), 0u);
}

TEST_CASE("designware ssi: the cancel of a queued transfer makes poll() due") {
  fixture<native_t> f(true);
  auto d = f.ctl.attach({.chip_select = 0, .max_hz = 1'000'000});
  REQUIRE(d.has_value());
  io::cancel_source source;
  spi::completion a, b, c;
  f.model.stall_after = 1; // the one in flight ends only at its bound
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

TEST_CASE("designware ssi: a canceled wait for one select's idle time does not delay another's") {
  fixture<gpio_t> f;
  auto slow = f.ctl.attach({.chip_select = 0, .max_hz = 1'000'000, .cs_idle_ns = 1'000'000'000});
  auto other = f.ctl.attach({.chip_select = 1, .max_hz = 1'000'000});
  REQUIRE((slow.has_value() && other.has_value()));
  spi::completion a, b, c;
  REQUIRE(f.run(send(*slow, filled(f, 1), message::write(1), a)));
  io::cancel_source source;
  start_detached(send(*slow, filled(f, 1), message::write(1), b, source.token()));
  f.ctl.poll(); // waits out select 0's second
  CHECK(f.ctl.next_due() > f.model.clock.at);
  source.request_cancel();
  f.ctl.poll();
  CHECK_EQ(b.status.error_or(no_error), error::canceled);
  start_detached(send(*other, filled(f, 1), message::write(1), c));
  CHECK(f.ctl.next_due() <= f.model.clock.at);
  REQUIRE(f.run(send(*other, filled(f, 1), message::write(1), a)));
  CHECK(c.status.has_value());
}

TEST_CASE("designware ssi: an active-high GPIO select idles low from attach") {
  fixture<gpio_t> f;
  echo_target t;
  f.model.connect_gpio(1, t, true);
  const auto edges = f.model.cs_edges;
  auto d =
      f.ctl.attach({.chip_select = 1, .cs = spi::cs_polarity::active_high, .max_hz = 1'000'000});
  REQUIRE(d.has_value());
  CHECK_EQ(f.model.cs_edges, edges + 1); // driven to its idle level at once
  CHECK_EQ(t.selects, 0u);
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 3), message::write(3), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(t.selects, 1u);
  CHECK_EQ(t.deselects, 1u);
}

TEST_CASE("designware ssi: words of 4 and 32 bits") {
  fixture<gpio_t> f;
  echo_target t;
  f.model.connect_gpio(0, t);
  auto narrow = f.ctl.attach({.chip_select = 0, .word_bits = 4, .max_hz = 1'000'000});
  REQUIRE(narrow.has_value());
  spi::completion c;
  lease buf = f.buffer();
  auto s = buf.append(2);
  s[0] = std::byte{0xa5};
  s[1] = std::byte{0x03};
  CHECK(f.run(send(*narrow, std::move(buf), message::exchange(2), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(t.got[0], 0x5u);
  CHECK_EQ(t.got[1], 0x3u);
  CHECK_EQ(c.buffer.bytes()[0], std::byte{0x0a});
  CHECK_EQ(t.config.word_bits, std::uint8_t{4});
  narrow = {};
  auto wide = f.ctl.attach({.chip_select = 0, .word_bits = 32, .max_hz = 1'000'000});
  REQUIRE(wide.has_value());
  lease w = f.buffer();
  auto ws = w.append(4);
  ws[0] = std::byte{0x78};
  ws[1] = std::byte{0x56};
  ws[2] = std::byte{0x34};
  ws[3] = std::byte{0x12};
  CHECK(f.run(send(*wide, std::move(w), message::exchange(4), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(t.got[2], 0x1234'5678u);
  CHECK_EQ(c.buffer.bytes()[3], std::byte{0xed});
  CHECK_EQ(f.model.violations(), 0u);
}

TEST_CASE("designware ssi: a dropped link is fault, the select released") {
  fixture<gpio_t> f;
  echo_target t;
  f.model.connect_gpio(0, t);
  auto d = f.ctl.attach({.chip_select = 0, .max_hz = 1'000'000});
  REQUIRE(d.has_value());
  f.model.gone = true;
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 4), message::write(4), c)));
  CHECK_EQ(c.status.error_or(no_error), error::fault);
  CHECK(f.ctl.stats().gone > 0u);
  CHECK_EQ(t.selects, t.deselects);
}
