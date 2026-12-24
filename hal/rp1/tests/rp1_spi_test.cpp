// rp1 SPI: rp1::spi_block on the simulated RP1, with designware's DW_apb_ssi model attached
// as SPI0 and its interrupt as the block's MSI-X source (vector 19). Decision 0088's SPI
// contract on the block's own SS_n lines and on GPIO chip selects (bank 0's RIO outputs,
// followed through the GPIO model's wires), polled and by MSI; the instances' chip-select
// counts and the slave-only refusals; a transfer longer than the FIFO on a GPIO select; and
// nothing reaching an unmodelled block.
#include "designware_rig.hpp"
#include "gpio_model.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <vtr/coro/task.hpp>
#include <vtr/designware/testing/ssi_model.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/rp1/gpio.hpp>
#include <vtr/rp1/spi.hpp>
#include <vtr/spi/testing/contract.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace rp1_tests;
using designware::testing::ssi_model;
using spi::message;
using spi::testing::recorder;

namespace {

constexpr auto no_spi_error = static_cast<spi::error>(0xff);
constexpr unsigned spi0_vector = 19;                  // Table 2's SPI0 interrupt
constexpr std::array<std::uint32_t, 2> cs_pins{8, 7}; // the header's CE0 and CE1
constexpr unsigned msi_line = 11;

using gmodel = gpio_model<model>;
using bank_t = rp1::gpio_bank<window, false>;
using selects_t = rp1::spi_gpio_selects<window, false, 2>;
using native_t = rp1::spi_block<window, vclock>;
using gpio_t = rp1::spi_block<window, vclock, selects_t>;

static_assert(spi::controller<native_t>);
static_assert(spi::controller<gpio_t>);
static_assert(designware::ssi_chip_selects<selects_t>);

static_assert(rp1::native_selects(rp1::block_id::spi1) == 3);
static_assert(rp1::native_selects(rp1::block_id::spi6) == 3);
static_assert(rp1::native_selects(rp1::block_id::spi2) == 2);
static_assert(rp1::native_selects(rp1::block_id::spi3) == 2);
static_assert(rp1::native_selects(rp1::block_id::spi5) == 2);
static_assert(rp1::native_selects(rp1::block_id::spi8) == 2);
static_assert(rp1::native_selects(rp1::block_id::spi4) == 0); // slave only
static_assert(rp1::native_selects(rp1::block_id::spi7) == 0); // slave only
static_assert(rp1::native_selects(rp1::block_id::i2c0) == 0);

inline rp1::gpio_blocks<window> blocks_of(chip& c) {
  auto r = rp1::claim_gpio(c);
  if (!r)
    std::abort(); // the chip is brought up just before: a claim cannot fail
  return std::move(*r);
}
inline rp1::peripheral<window> claim(chip& c, rp1::block_id id) {
  auto r = c.claim(id);
  if (!r)
    std::abort();
  return std::move(*r);
}

// The Pi 5 rig: the chip, the GPIO model and bank, the bus model as block `id` (SPI0 unless
// given; its interrupt is SPI0's vector), and the block, on four native selects (B =
// native_t) or on two GPIO selects (gpio_t, no native ones).
template <class B>
struct rig {
  static constexpr bool gpio = !std::is_same_v<B, native_t>;
  explicit rig(bool irqs = false, rp1::block_id id = rp1::block_id::spi0,
               std::uint32_t selects = gpio ? 0 : 4)
      : started(fx.bring_up(ch).has_value()), gm(fx.rp1),
        bank(blocks_of(ch), rp1::bank_voltage::v3_3), dev(bus_model, fx.rp1, id), interrupts(irqs),
        blk(make(ch, id, bus_model, bank, {.native_selects = selects, .interrupts = irqs})) {
    bus_model.hook_ctx = this;
    bus_model.on_irq = [](void* ctx, bool level) {
      static_cast<rig*>(ctx)->fx.rp1.set_source(spi0_vector, level);
    };
    gm.hook_ctx = this;
    gm.on_pin = [](void* ctx, std::uint32_t n) { static_cast<rig*>(ctx)->follow_pin(n); };
    if constexpr (gpio) {
      bus_model.connect_gpio(0, t0);
      bus_model.connect_gpio(1, t1);
    } else {
      bus_model.connect_native(0, t0);
      bus_model.connect_native(1, t1);
    }
    if (irqs)
      routed = blk.route(msi_lines{}, msi_line).has_value();
    block_started = blk.start().has_value();
  }
  static B make(chip& c, rp1::block_id id, ssi_model& bus_model, bank_t& bank,
                const designware::ssi_config& cfg) {
    if constexpr (gpio) {
      auto s = selects_t::take(bank, cs_pins);
      if (!s)
        std::abort();
      return B(claim(c, id), bus_model.clock, cfg, std::move(*s));
    } else {
      return B(claim(c, id), bus_model.clock, cfg);
    }
  }
  // A GPIO select's wire is the bus model's chip-select line.
  void follow_pin(std::uint32_t n) {
    for (std::uint32_t i = 0; i < cs_pins.size(); ++i)
      if (cs_pins[i] == n)
        bus_model.drive_cs(i, gm.wire(n));
  }

  fixture fx;
  chip ch;
  bool started;
  gmodel gm;
  bank_t bank;
  ssi_model bus_model;
  dw_block<ssi_model> dev;
  bool interrupts;
  B blk;
  recorder t0, t1;
  fixed_buffer_pool<512, 16> pool;
  bool routed = true, block_started = false;
  designware::testing::run_stats last{};

  [[nodiscard]] bool ready() const { return started && routed && block_started; }
  [[nodiscard]] bool clean() const {
    return fx.rp1.unmodelled == 0 && fx.rp1.faults == 0 && bus_model.violations() == 0 &&
           gm.unknown == 0;
  }

  // The contract's fixture.
  using controller_type = B;
  B& controller() { return blk; }
  recorder& target(std::uint32_t cs) { return cs == 0 ? t0 : t1; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return run_on(blk, bus_model, fx.rp1, std::move(t), interrupts, &last); }
  void inject(spi::error e, std::uint32_t after) {
    if (e == spi::error::timeout)
      bus_model.stall_after = static_cast<int>(after);
    else
      bus_model.overrun_after = static_cast<int>(after);
  }
};

template <class D>
task<void> send(D& d, lease buf, message msg, spi::completion& out) {
  out = co_await d.transfer(std::move(buf), msg);
}

template <class B>
void run_contract(bool interrupts) {
  for (const char* name : spi::testing::case_names) {
    rig<B> r(interrupts);
    REQUIRE(r.ready());
    const auto res = spi::testing::run_case(r, name);
    if (!res.ok())
      std::fprintf(stderr, "  spi contract case %s failed at line %d: %s\n", res.suite_case,
                   res.line, res.expr);
    CHECK(res.ok());
    CHECK(r.clean());
  }
}

} // namespace

TEST_CASE("rp1 spi: SPI0's own selects pass the SPI contract, polled") {
  run_contract<native_t>(false);
}
TEST_CASE("rp1 spi: SPI0's own selects pass the SPI contract, driven by its MSI") {
  run_contract<native_t>(true);
}
TEST_CASE("rp1 spi: GPIO selects pass the SPI contract, polled") { run_contract<gpio_t>(false); }
TEST_CASE("rp1 spi: GPIO selects pass the SPI contract, driven by its MSI") {
  run_contract<gpio_t>(true);
}

TEST_CASE("rp1 spi: a GPIO select carries more than the FIFO, by MSI, the select on its pin") {
  rig<gpio_t> r(true);
  REQUIRE(r.ready());
  auto d = r.blk.attach({.chip_select = 0, .max_hz = 10'000'000});
  REQUIRE(d.has_value());
  CHECK(r.gm.wire(cs_pins[0])); // active low: idle high
  const unsigned edges = r.gm.state(cs_pins[0]).wire_changes;
  lease buf = r.buffer();
  (void)buf.append(300);
  spi::completion c;
  CHECK(r.run(send(*d, std::move(buf), message::write(300), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(c.transferred, 300u);
  CHECK_EQ(r.t0.words, 300u);
  CHECK_EQ(r.t0.selects, 1u);
  CHECK_EQ(r.gm.state(cs_pins[0]).wire_changes - edges, 2u); // down once, up once
  CHECK(r.gm.wire(cs_pins[0]));
  CHECK(r.fx.rp1.msis_for(spi0_vector) > 0u);
  CHECK_EQ(r.fx.rp1.msi_count(), r.fx.rp1.msis_for(spi0_vector));
  CHECK(r.last.irq_polls < 40u);
  CHECK(!r.fx.rp1.pcie().iack_masked(spi0_vector));
  CHECK(r.clean());
}

TEST_CASE("rp1 spi: the rate comes from clk_sys and the FIFO depth is probed") {
  rig<native_t> r;
  REQUIRE(r.ready());
  CHECK_EQ(r.blk.block().clock_hz(), 200'000'000u);
  auto d = r.blk.attach({.chip_select = 3, .max_hz = 10'000'000});
  REQUIRE(d.has_value());
  CHECK_EQ(d->clock_hz(), 10'000'000u); // a divider of 20
  CHECK_EQ(r.blk.controller().tx_depth(), 32u);
  CHECK_EQ(r.blk.attach({.chip_select = 4, .max_hz = 1'000'000}).error_or(no_spi_error),
           spi::error::invalid_argument); // SPI0 has four
}

TEST_CASE("rp1 spi: more native selects than the instance has SS_n lines are refused") {
  {
    rig<native_t> r(false, rp1::block_id::spi2, 2); // SPI2 has two
    REQUIRE(r.ready());
    CHECK(r.blk.attach({.chip_select = 1, .max_hz = 1'000'000}).has_value());
    CHECK_EQ(r.blk.attach({.chip_select = 2, .max_hz = 1'000'000}).error_or(no_spi_error),
             spi::error::invalid_argument);
    CHECK(r.clean());
  }
  rig<native_t> r(false, rp1::block_id::spi2, 3);
  CHECK(!r.block_started);
  CHECK_EQ(r.blk.start().error_or(no_spi_error), spi::error::invalid_argument);
  CHECK_EQ(r.blk.attach({.chip_select = 0, .max_hz = 1'000'000}).error_or(no_spi_error),
           spi::error::fault);
  CHECK(r.clean());
}

TEST_CASE("rp1 spi: the slave-only instances and other blocks are refused") {
  for (const rp1::block_id id : {rp1::block_id::spi4, rp1::block_id::spi7, rp1::block_id::i2c0}) {
    rig<native_t> r(false, id);
    CHECK(!r.block_started);
    CHECK_EQ(r.blk.start().error_or(no_spi_error), spi::error::unsupported);
    CHECK_EQ(r.fx.rp1.unmodelled, 0u); // refused before any access
  }
}

TEST_CASE("rp1 spi: a dropped link is fault") {
  rig<native_t> r;
  REQUIRE(r.ready());
  auto d = r.blk.attach({.chip_select = 0, .max_hz = 1'000'000});
  REQUIRE(d.has_value());
  r.fx.rp1.link_down();
  spi::completion c;
  lease buf = r.buffer();
  (void)buf.append(4);
  CHECK(r.run(send(*d, std::move(buf), message::write(4), c)));
  CHECK_EQ(c.status.error_or(no_spi_error), spi::error::fault);
}
