// designware SSI over DMA: ssi_controller with ssi_axi_dma (ssi_dma.hpp) over the SSI register
// model and the DW_axi_dmac model in lockstep, the engine reaching the test's memory and the
// SSI block's DR through one port: decision 0088's contract suite on native and GPIO selects,
// polled and by interrupt; a native select past the FIFO's burst; the handshake levels and
// DMACR; the FIFO never overflowing; a chain's error, a channel that will not stop, a refusal
// by the domain (the FIFO path takes over), the bound, and a dropped link.
#include <cstdio>
#include <cstring>
#include <vtr/designware/axi_dmac.hpp>
#include <vtr/designware/ssi.hpp>
#include <vtr/designware/ssi_dma.hpp>
#include <vtr/designware/testing/axi_dmac_model.hpp>
#include <vtr/designware/testing/drive.hpp>
#include <vtr/designware/testing/lockstep.hpp>
#include <vtr/designware/testing/ssi_model.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/spi/testing/contract.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using designware::testing::axi_dmac_model;
using designware::testing::dma_request;
using designware::testing::drive;
using designware::testing::ssi_model;
using spi::error;
using spi::message;
using spi::testing::recorder;

namespace {

constexpr auto no_error = static_cast<error>(0xff);
constexpr std::uint64_t dr_bus = 0x1f'0000'0060; // the SSI's DR as the engine sees it
constexpr std::uint8_t tx_hs = 13, rx_hs = 12;

// The engine reaches host memory at its own address (inside `lo`..`hi`, the fixture), and
// the SSI's DR at dr_bus. `refuse` makes every map fail.
struct host_domain {
  static constexpr bool coherent = true;
  const std::byte *lo = nullptr, *hi = nullptr;
  bool refuse = false;
  unsigned maps = 0, unmaps = 0;
  std::expected<dma_addr, machine::dma_error> translate(std::span<const std::byte> s) const {
    if (refuse || s.data() < lo || s.data() + s.size() > hi)
      return std::unexpected(machine::dma_error::unaddressable);
    return dma_addr{reinterpret_cast<std::uintptr_t>(s.data())};
  }
  std::expected<dma_addr, machine::dma_error> map(const lease& buffer, machine::dma_direction) {
    const auto a = translate(machine::dma_range(buffer));
    maps += a ? 1u : 0u;
    return a;
  }
  void unmap(const lease&, machine::dma_direction) { ++unmaps; }
  std::expected<dma_addr, machine::dma_error> map_static(std::span<const std::byte> s) {
    return translate(s);
  }
  void unmap_static(std::span<const std::byte>) {}
};
static_assert(machine::dma_domain<host_domain>);
// The same as a domain that is not coherent.
struct line_domain : host_domain {
  static constexpr bool coherent = false;
};

// The engine's port: host memory between lo and hi, the SSI's DR, and its handshakes.
struct port final : designware::testing::axi_port {
  const std::byte *lo = nullptr, *hi = nullptr;
  ssi_model* ssi = nullptr;
  unsigned dr_widths[5]{};
  bool in(std::uint64_t a, unsigned n) const {
    const auto at = reinterpret_cast<std::uintptr_t>(lo);
    return a >= at && a + n <= at + static_cast<std::uintptr_t>(hi - lo);
  }
  bool read(std::uint64_t a, unsigned n, std::uint32_t& out) override {
    out = 0;
    if (a == dr_bus) {
      ++dr_widths[n];
      out = ssi->read(designware::ssi_regs::dr0);
      return true;
    }
    if (!in(a, n))
      return false;
    std::memcpy(&out, reinterpret_cast<const void*>(static_cast<std::uintptr_t>(a)), n);
    return true;
  }
  bool write(std::uint64_t a, unsigned n, std::uint32_t v) override {
    if (a == dr_bus) {
      ++dr_widths[n];
      ssi->write(designware::ssi_regs::dr0, v);
      return true;
    }
    if (!in(a, n))
      return false;
    std::memcpy(reinterpret_cast<void*>(static_cast<std::uintptr_t>(a)), &v, n);
    return true;
  }
  dma_request request(unsigned hs) override {
    if (hs == tx_hs)
      return ssi->dma_request_for(true);
    if (hs == rx_hs)
      return ssi->dma_request_for(false);
    return dma_request::none;
  }
};
port make_port(ssi_model* ssi) {
  port p;
  p.ssi = ssi;
  return p;
}

// GPIO chip selects over the model.
struct model_selects {
  ssi_model* model = nullptr;
  std::uint32_t lines = 2;
  [[nodiscard]] std::uint32_t count() const noexcept { return lines; }
  void drive(std::uint32_t i, bool level) noexcept { model->drive_cs(i, level); }
};

using vclock = designware::testing::vclock;
using dmac_t = designware::axi_dmac<axi_dmac_model::bus, host_domain>;
using path_t = designware::ssi_axi_dma<dmac_t>;
using native_t =
    designware::ssi_controller<ssi_model::bus, vclock, designware::no_gpio_selects, 8, path_t>;
using gpio_t = designware::ssi_controller<ssi_model::bus, vclock, model_selects, 8, path_t>;
using sim_t = designware::testing::lockstep<axi_dmac_model, ssi_model>;

static_assert(spi::controller<native_t>);
static_assert(spi::controller<gpio_t>);
// Pay-for-use: without a DMA path the controller carries none of its state.
static_assert(sizeof(designware::ssi_controller<ssi_model::bus, vclock>) <
              sizeof(native_t) - sizeof(path_t));

constexpr std::size_t items_per_channel = 8;

// The controllers over the models; everything the engine reaches lives inside it.
template <class C>
struct fixture {
  explicit fixture(bool irqs = false, const ssi_model::options& o = {},
                   designware::axi_dmac_config dc = {.max_block_items = 64})
      : model(o), interrupts(irqs) {
    dc.interrupts = irqs;
    domain.lo = engine_port.lo = reinterpret_cast<const std::byte*>(this);
    domain.hi = engine_port.hi = reinterpret_cast<const std::byte*>(this + 1);
    dmac.emplace(axi_dmac_model::bus(engine), domain, dc);
    dma_started = dmac->start().has_value();
    auto tx = dmac->claim(0, std::span(items).first(items_per_channel));
    auto rx = dmac->claim(1, std::span(items).subspan(items_per_channel));
    REQUIRE(tx.has_value() && rx.has_value());
    make(std::move(*tx), std::move(*rx));
    if constexpr (gpio) {
      model.connect_gpio(0, t0);
      model.connect_gpio(1, t1);
    } else {
      model.connect_native(0, t0);
      model.connect_native(1, t1);
    }
    started = dma_started && ctl->dma().ready() && ctl->start().has_value();
  }
  static constexpr bool gpio = !std::is_same_v<C, native_t>;
  alignas(64) std::array<designware::axi_lli, 2 * items_per_channel> items{};
  alignas(4) std::array<std::byte, 8> scratch{};
  fixed_buffer_pool<512, 16> pool;
  recorder t0, t1;
  ssi_model model;
  port engine_port = make_port(&model);
  axi_dmac_model engine{engine_port};
  sim_t sim{engine, model};
  host_domain domain;
  bool interrupts;
  std::optional<dmac_t> dmac;
  std::optional<C> ctl;
  bool started = false, dma_started = false;
  designware::testing::run_stats last{};

  void make(dmac_t::channel tx, dmac_t::channel rx) {
    designware::ssi_config c{.clock_hz = 200'000'000, .native_selects = gpio ? 0u : 2u};
    c.interrupts = interrupts;
    path_t path(
        std::move(tx), std::move(rx),
        {.dr = dma_addr{dr_bus}, .tx_handshake = tx_hs, .rx_handshake = rx_hs, .scratch = scratch});
    if constexpr (gpio)
      ctl.emplace(ssi_model::bus(model), engine.clock, c, model_selects{&model}, std::move(path));
    else
      ctl.emplace(ssi_model::bus(model), engine.clock, c, designware::no_gpio_selects{},
                  std::move(path));
  }
  using controller_type = C;
  C& controller() { return *ctl; }
  recorder& target(std::uint32_t cs) { return cs == 0 ? t0 : t1; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(*ctl, sim, std::move(t), interrupts, &last); }
  void inject(error e, std::uint32_t after) {
    if (e == error::timeout)
      model.stall_after = static_cast<int>(after);
    else
      model.overrun_after = static_cast<int>(after);
  }
  [[nodiscard]] unsigned violations() const { return model.violations() + engine.violations(); }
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
    CHECK_EQ(f.violations(), 0u);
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
task<void> send(D& d, lease buf, message m, spi::completion& out) {
  out = co_await d.transfer(std::move(buf), m);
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

TEST_CASE("designware ssi dma: native selects pass the SPI contract, polled") {
  run_contract<native_t>(false);
}
TEST_CASE("designware ssi dma: native selects pass the SPI contract, interrupt-driven") {
  run_contract<native_t>(true);
}
TEST_CASE("designware ssi dma: GPIO selects pass the SPI contract, polled") {
  run_contract<gpio_t>(false);
}
TEST_CASE("designware ssi dma: GPIO selects pass the SPI contract, interrupt-driven") {
  run_contract<gpio_t>(true);
}

TEST_CASE("designware ssi dma: a native select carries a transfer past the FIFO in one select") {
  for (const bool irqs : {false, true}) {
    fixture<native_t> f(irqs);
    REQUIRE(f.started);
    echo_target t;
    f.model.connect_native(0, t);
    auto d = f.ctl->attach({.chip_select = 0, .max_hz = 10'000'000});
    REQUIRE(d.has_value());
    spi::completion c;
    CHECK(f.run(send(*d, filled(f, 300), message::write_read(100, 200), c)));
    CHECK(c.status.has_value());
    CHECK_EQ(c.transferred, 300u);
    CHECK_EQ(c.buffer.size(), 300u);
    CHECK_EQ(t.selects, 1u); // the engine kept the TX FIFO from running dry
    CHECK_EQ(t.deselects, 1u);
    CHECK_EQ(t.words, 300u);
    CHECK_EQ(t.got[99], (99u * 7 + 1) & 0xffu);
    CHECK_EQ(t.got[100], 0u); // the fill word during the read
    CHECK_EQ(t.got[299], 0u);
    CHECK_EQ(c.buffer.bytes()[99], std::byte{(99 * 7 + 1) & 0xff}); // a write segment's stay
    CHECK_EQ(c.buffer.bytes()[100], std::byte{0xff});
    CHECK_EQ(c.buffer.bytes()[299], std::byte{0xff});
    CHECK_EQ(f.ctl->stats().dma, 1u);
    CHECK_EQ(f.engine_port.dr_widths[1], 600u); // 8-bit words are byte accesses
    CHECK_EQ(f.model.dmacr, 0u);                // cleared at the end
    CHECK_EQ(f.domain.maps, f.domain.unmaps);
    CHECK(f.model.max_rx_level <= 32u);
    CHECK_EQ(f.violations(), 0u);
    if (irqs)
      CHECK(f.last.irq_polls < 20u); // the engine's line, not a wake a word
  }
}

TEST_CASE("designware ssi dma: a slow TX channel: the FIFO filled first keeps a native select") {
  fixture<native_t> f;
  REQUIRE(f.started);
  echo_target t;
  f.model.connect_native(0, t);
  auto d = f.ctl->attach({.chip_select = 0, .max_hz = 10'000'000});
  REQUIRE(d.has_value());
  // A 5 us step: the first words come late and a select taken before the FIFO holds its
  // lead drops between bursts.
  f.engine.fault[0].lag = time::microseconds(5);
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 100), message::exchange(100), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(t.selects, 1u);
  CHECK_EQ(t.words, 100u);
  CHECK_EQ(f.violations(), 0u);
}

TEST_CASE("designware ssi dma: a path config valid() refuses leaves the path not ready") {
  alignas(4) std::array<std::byte, 12> scratch{};
  const designware::ssi_dma_config good{
      .tx_handshake = tx_hs, .rx_handshake = rx_hs, .scratch = scratch};
  CHECK(good.valid());
  auto short_scratch = good;
  short_scratch.scratch = std::span(scratch).first(4);
  CHECK(!short_scratch.valid());
  auto misaligned = good;
  misaligned.scratch = std::span(scratch).subspan(2, 8);
  CHECK(!misaligned.valid());
  auto same = good;
  same.rx_handshake = tx_hs;
  CHECK(!same.valid());
  auto prio = good;
  prio.priority = 8;
  CHECK(!prio.valid());
  path_t none(dmac_t::channel{}, dmac_t::channel{}, good);
  CHECK(!none.ready()); // no channels
}

TEST_CASE("designware ssi dma: not coherent, a read into a shared cache line is refused") {
  using line_dmac = designware::axi_dmac<axi_dmac_model::bus, line_domain>;
  fixture<gpio_t> f; // for its models and its memory
  line_domain domain;
  domain.lo = f.domain.lo;
  domain.hi = f.domain.hi;
  line_dmac dmac(axi_dmac_model::bus(f.engine), domain, {.max_block_items = 64});
  REQUIRE(dmac.start().has_value());
  auto tx = dmac.claim(0, std::span(f.items).first(items_per_channel));
  auto rx = dmac.claim(1, std::span(f.items).subspan(items_per_channel));
  REQUIRE((tx.has_value() && rx.has_value()));
  designware::ssi_axi_dma<line_dmac> path(
      std::move(*tx), std::move(*rx),
      {.dr = dma_addr{dr_bus}, .tx_handshake = tx_hs, .rx_handshake = rx_hs, .scratch = f.scratch});
  REQUIRE(path.ready());
  lease memory = f.pool.try_acquire();
  std::byte* const line = memory.append(256).data(); // the pool's buffers start on a line
  REQUIRE(reinterpret_cast<std::uintptr_t>(line) % 64 == 0);
  const auto begin = [&path](std::span<std::byte> storage, const message& m) {
    lease buffer = lease::borrow(storage);
    buffer.append(40);
    const auto how = path.begin(buffer, m, 8, 0, 4);
    CHECK(path.finish());
    return how;
  };
  using designware::ssi_dma_start;
  const auto maps = domain.maps;
  CHECK(begin({line, 40}, message::exchange(40)) == ssi_dma_start::refused); // the last line
  CHECK(begin({line + 24, 40}, message::write_read(8, 32)) == ssi_dma_start::refused); // the first
  CHECK_EQ(domain.maps, maps);
  CHECK(begin({line, 40}, message::write(40)) == ssi_dma_start::started); // nothing comes back
  CHECK(begin({line, 64}, message::exchange(40)) == ssi_dma_start::started);
}

TEST_CASE("designware ssi dma: the handshake levels follow the FIFO depth") {
  for (const std::uint32_t depth : {8u, 16u, 32u}) {
    fixture<native_t> f(false, {.tx_depth = depth, .rx_depth = depth});
    REQUIRE(f.started);
    const std::uint32_t burst = depth >= 32 ? 8 : depth >= 16 ? 4 : 1;
    CHECK_EQ(f.ctl->dma_burst(), burst);
    auto d = f.ctl->attach({.chip_select = 0, .word_bits = 16, .max_hz = 10'000'000});
    REQUIRE(d.has_value());
    spi::completion c;
    CHECK(f.run(send(*d, filled(f, 200), message::exchange(200), c)));
    CHECK(c.status.has_value());
    CHECK_EQ(f.model.dmatdlr, depth - burst);
    CHECK_EQ(f.model.dmardlr, burst - 1);
    CHECK_EQ(f.engine_port.dr_widths[2], 200u);
    CHECK_EQ(f.model.tx_over, 0u);
    CHECK_EQ(f.violations(), 0u);
  }
}

TEST_CASE("designware ssi dma: a GPIO select keeps its setup time with the FIFO filled first") {
  fixture<gpio_t> f;
  REQUIRE(f.started);
  echo_target t;
  f.model.connect_gpio(0, t);
  auto d = f.ctl->attach({.chip_select = 0, .max_hz = 10'000'000, .cs_setup_ns = 5'000});
  REQUIRE(d.has_value());
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 100), message::write(100), c)));
  CHECK(c.status.has_value());
  CHECK(f.model.first_word_at - f.model.selected_at >= time::nanoseconds(5'000));
  CHECK_EQ(t.words, 100u);
  CHECK_EQ(f.violations(), 0u);
}

TEST_CASE("designware ssi dma: a chain's error is fault, the next transfer works") {
  fixture<native_t> f;
  REQUIRE(f.started);
  auto d = f.ctl->attach({.chip_select = 0, .max_hz = 10'000'000});
  REQUIRE(d.has_value());
  f.engine.fault[1].error_after = 20; // the RX chain
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 100), message::exchange(100), c)));
  CHECK_EQ(c.status.error_or(no_error), error::fault);
  CHECK(c.transferred < 100u);
  CHECK_EQ(c.buffer.size(), 100u);
  CHECK_EQ(f.ctl->stats().dma_faults, 1u);
  CHECK_EQ(f.model.dmacr, 0u);
  CHECK(!f.model.enabled());
  CHECK(!f.engine.running(0) && !f.engine.running(1));
  CHECK_EQ(f.domain.maps, f.domain.unmaps);
  f.engine.fault[1].error_after = -1;
  CHECK(f.run(send(*d, filled(f, 100), message::exchange(100), c)));
  CHECK(c.status.has_value());
}

TEST_CASE("designware ssi dma: a chain's error before the select is fault, not the bound") {
  fixture<gpio_t> f;
  REQUIRE(f.started);
  echo_target t;
  f.model.connect_gpio(0, t);
  auto d = f.ctl->attach({.chip_select = 0, .max_hz = 10'000'000});
  REQUIRE(d.has_value());
  f.engine.fault[0].error_after = 1; // the TX chain fails after its first item
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 100), message::exchange(100), c)));
  CHECK_EQ(c.status.error_or(no_error), error::fault);
  CHECK_EQ(f.ctl->stats().dma_faults, 1u);
  CHECK_EQ(f.ctl->stats().timeouts, 0u);
  CHECK_EQ(t.words, 0u);
  CHECK_EQ(f.model.dmacr, 0u);
}

TEST_CASE("designware ssi dma: with a slow RX channel the transfer ends when the last word is in") {
  for (const bool irqs : {false, true}) {
    fixture<gpio_t> f(irqs);
    REQUIRE(f.started);
    echo_target t;
    f.model.connect_gpio(0, t);
    auto d = f.ctl->attach({.chip_select = 0, .max_hz = 10'000'000});
    REQUIRE(d.has_value());
    f.engine.fault[1].lag = time::microseconds(20); // the wire is done long before RX
    spi::completion c;
    CHECK(f.run(send(*d, filled(f, 24), message::exchange(24), c)));
    CHECK(c.status.has_value());
    CHECK_EQ(c.transferred, 24u);
    CHECK_EQ(t.words, 24u);
    for (std::uint32_t i = 0; i < 24; ++i)
      CHECK_EQ(c.buffer.bytes()[i], static_cast<std::byte>(~(i * 7 + 1)));
    CHECK(!f.engine.running(0) && !f.engine.running(1));
    CHECK_EQ(f.violations(), 0u);
  }
}

TEST_CASE("designware ssi dma: a channel that will not stop keeps the lease, then fault") {
  fixture<native_t> f;
  REQUIRE(f.started);
  auto d = f.ctl->attach({.chip_select = 0, .max_hz = 10'000'000});
  REQUIRE(d.has_value());
  f.engine.fault[0].stall = true; // TX never moves: the bound ends it
  f.engine.fault[0].ignore_disable = true;
  f.engine.fault[0].ignore_abort = true;
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 100), message::exchange(100), c)));
  CHECK_EQ(c.status.error_or(no_error), error::fault);
  CHECK_EQ(c.buffer.size(), 0u); // the engine may still write it: kept
  CHECK_EQ(f.ctl->stats().quarantined, 1u);
  CHECK(f.ctl->dma().tx().wedged());
  // A FIFO-sized transfer still goes by the FIFO; a longer one on a native select cannot.
  CHECK(f.run(send(*d, filled(f, 16), message::exchange(16), c)));
  CHECK(c.status.has_value());
  CHECK(f.run(send(*d, filled(f, 100), message::exchange(100), c)));
  CHECK_EQ(c.status.error_or(no_error), error::fault);
  CHECK_EQ(c.buffer.size(), 100u);
}

TEST_CASE("designware ssi dma: a lease the domain refuses goes by the FIFO where it can") {
  fixture<gpio_t> f;
  REQUIRE(f.started);
  echo_target t;
  f.model.connect_gpio(0, t);
  auto d = f.ctl->attach({.chip_select = 0, .max_hz = 10'000'000});
  REQUIRE(d.has_value());
  f.domain.refuse = true;
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 100), message::exchange(100), c)));
  CHECK(c.status.has_value());
  CHECK_EQ(t.words, 100u);
  CHECK_EQ(f.ctl->stats().dma, 0u);
  CHECK_EQ(f.ctl->stats().dma_refused, 1u);
  CHECK_EQ(f.engine_port.dr_widths[1], 0u);
  CHECK_EQ(f.violations(), 0u);
  fixture<native_t> n;
  REQUIRE(n.started);
  auto nd = n.ctl->attach({.chip_select = 0, .max_hz = 10'000'000});
  REQUIRE(nd.has_value());
  n.domain.refuse = true;
  spi::completion nc;
  CHECK(n.run(send(*nd, filled(n, 100), message::exchange(100), nc)));
  CHECK_EQ(nc.status.error_or(no_error), error::unsupported);
  CHECK(n.run(send(*nd, filled(n, 32), message::exchange(32), nc)));
  CHECK(nc.status.has_value());
}

TEST_CASE("designware ssi dma: a stalled bus is timeout, the chains stopped") {
  fixture<native_t> f;
  REQUIRE(f.started);
  auto d = f.ctl->attach({.chip_select = 0, .max_hz = 10'000'000});
  REQUIRE(d.has_value());
  f.model.stall_after = 40;
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 100), message::exchange(100), c)));
  CHECK_EQ(c.status.error_or(no_error), error::timeout);
  CHECK_EQ(f.ctl->stats().timeouts, 1u);
  CHECK(!f.engine.running(0) && !f.engine.running(1));
  CHECK_EQ(c.buffer.size(), 100u);
  CHECK_EQ(f.domain.maps, f.domain.unmaps);
}

TEST_CASE("designware ssi dma: a dropped link is fault, the chains stopped") {
  fixture<native_t> f;
  REQUIRE(f.started);
  auto d = f.ctl->attach({.chip_select = 0, .max_hz = 10'000'000});
  REQUIRE(d.has_value());
  f.model.stall_after = 40;
  f.model.gone = true;
  spi::completion c;
  CHECK(f.run(send(*d, filled(f, 100), message::exchange(100), c)));
  CHECK_EQ(c.status.error_or(no_error), error::fault);
  CHECK(!f.engine.running(0) && !f.engine.running(1));
  CHECK_EQ(f.domain.maps, f.domain.unmaps);
}
