// rp1 DMA: rp1::dma_block on the simulated RP1, with designware's DW_axi_dmac model attached
// as the DMA block, reaching RP1's SRAM and blocks through the model's device_access, and its
// interrupt as the block's MSI-X source. A copy within the SRAM, polled and by MSI; SPI0 over
// DMA (rp1::ssi_dma_for, designware::ssi_axi_dma) carrying a native-select transfer past the
// FIFO, polled and by MSI; the handshake table; the SRAM domain's bounds; the refusals of a
// block that is not the DMA controller and of a lease outside the SRAM; a dropped link.
#include "designware_rig.hpp"

#include <array>
#include <cstdlib>
#include <cstring>
#include <vtr/coro/task.hpp>
#include <vtr/designware/axi_dma_queue.hpp>
#include <vtr/designware/ssi_dma.hpp>
#include <vtr/designware/testing/axi_dmac_model.hpp>
#include <vtr/designware/testing/lockstep.hpp>
#include <vtr/designware/testing/ssi_model.hpp>
#include <vtr/rp1/dma.hpp>
#include <vtr/rp1/spi.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace rp1_tests;
using designware::dma_error;
using designware::testing::axi_dmac_model;
using designware::testing::dma_request;
using designware::testing::ssi_model;
using spi::message;

namespace {

constexpr unsigned msi_line = 11;
const unsigned dma_vector = rp1::info(rp1::block_id::dma).first_source;
const unsigned spi0_vector = rp1::info(rp1::block_id::spi0).first_source;

static_assert(rp1::spi_dreq(rp1::block_id::spi0, false) == 0x0c);
static_assert(rp1::spi_dreq(rp1::block_id::spi0, true) == 0x0d);
static_assert(rp1::spi_dreq(rp1::block_id::spi5, true) == 0x17);
static_assert(rp1::spi_dreq(rp1::block_id::spi6, false) == 0x32);
static_assert(rp1::spi_dreq(rp1::block_id::spi8, true) == 0x37);
static_assert(!rp1::spi_dreq(rp1::block_id::i2c0, true));
static_assert(rp1::i2s_dreq(rp1::block_id::i2s0, true) == 0x20);
static_assert(rp1::i2s_dreq(rp1::block_id::i2s2, false) == 0x23);
static_assert(!rp1::i2s_dreq(rp1::block_id::spi0, true));

using dma_t = rp1::dma_block<window>;
using dmac_t = dma_t::controller_type;
using queue_t = designware::axi_dma_queue<dmac_t, vclock>;
using path_t = designware::ssi_axi_dma<dmac_t>;
using spi_t = rp1::spi_block<window, vclock, designware::no_gpio_selects, path_t>;

inline rp1::peripheral<window> claim(chip& c, rp1::block_id id) {
  auto r = c.claim(id);
  if (!r)
    std::abort();
  return std::move(*r);
}

// The engine's port: RP1's fabric (the model's device_access), and SPI0's handshakes.
struct fabric final : designware::testing::axi_port {
  model* rp1 = nullptr;
  ssi_model* spi = nullptr;
  bool read(std::uint64_t a, unsigned n, std::uint32_t& out) override {
    return rp1->device_access(a, n, false, out);
  }
  bool write(std::uint64_t a, unsigned n, std::uint32_t v) override {
    return rp1->device_access(a, n, true, v);
  }
  dma_request request(unsigned hs) override {
    if (spi != nullptr && hs == *rp1::spi_dreq(rp1::block_id::spi0, true))
      return spi->dma_request_for(true);
    if (spi != nullptr && hs == *rp1::spi_dreq(rp1::block_id::spi0, false))
      return spi->dma_request_for(false);
    return dma_request::none;
  }
};
fabric make_fabric(model* rp1, ssi_model* spi) {
  fabric f;
  f.rp1 = rp1;
  f.spi = spi;
  return f;
}

// The engine as an RP1 block, its interrupt output followed into the block's source after
// every step of time.
struct engine_view {
  axi_dmac_model* engine;
  model* rp1;
  vclock& clock;
  void sync() { rp1->set_source(dma_vector, engine->irq()); }
  [[nodiscard]] time::instant next_due() { return engine->next_due(); }
  void advance_to(time::instant t) {
    engine->advance_to(t);
    sync();
  }
  [[nodiscard]] bool irq() const { return engine->irq(); }
};

// The chip, the engine's model as the DMA block, and the block on an SRAM domain over the
// model's SRAM; items in the SRAM's first 2 KiB, data after them.
struct rig {
  explicit rig(bool irqs = false, rp1::block_id id = rp1::block_id::dma)
      : started(fx.bring_up(ch).has_value()), dev(engine, fx.rp1, rp1::block_id::dma),
        interrupts(irqs), blk(claim(ch, id), rp1::sram_domain({sram(), rp1::sram_bytes}),
                              {.max_block_items = 64, .interrupts = irqs}) {
    if (irqs)
      routed = blk.route(msi_lines{}, msi_line).has_value();
    block_started = blk.start().has_value();
  }
  std::byte* sram() { return reinterpret_cast<std::byte*>(fx.rp1.sram()); }
  std::span<designware::axi_lli> items(unsigned ch_index) {
    return {reinterpret_cast<designware::axi_lli*>(sram()) + ch_index * 16, 16};
  }
  static constexpr std::size_t data_at = 2048;
  lease buf(std::size_t off, std::uint32_t n) {
    lease held = lease::borrow(std::span<std::byte>(sram() + data_at + off, n));
    held.append(n);
    return held;
  }
  std::byte* at(std::size_t off) { return sram() + data_at + off; }

  fixture fx;
  chip ch;
  bool started;
  fabric port = make_fabric(&fx.rp1, nullptr);
  axi_dmac_model engine{port};
  dw_block<axi_dmac_model> dev;
  bool interrupts;
  dma_t blk;
  bool routed = true, block_started = false;
  designware::testing::run_stats last{};
  [[nodiscard]] bool ready() const { return started && routed && block_started; }
  [[nodiscard]] bool clean() const {
    return fx.rp1.unmodelled == 0 && fx.rp1.faults == 0 && fx.rp1.device_faults == 0 &&
           engine.violations() == 0;
  }
};

// drive()'s driver for a queue: its poll, then the source followed and acknowledged.
struct queue_driver {
  queue_t* queue;
  rig* bench;
  msi_view<engine_view>* view;
  bool poll() {
    view->seen = bench->fx.rp1.msi_count();
    const bool any = queue->poll();
    view->bus_model->sync();
    bench->blk.acknowledge();
    return any;
  }
  [[nodiscard]] time::instant next_due() const { return queue->next_due(); }
};

bool run_queue(rig& r, queue_t& q, task<void> work) {
  engine_view ev{&r.engine, &r.fx.rp1, r.engine.clock};
  msi_view<engine_view> view{&ev, &r.fx.rp1, r.engine.clock};
  view.seen = r.fx.rp1.msi_count();
  queue_driver driver{&q, &r, &view};
  return designware::testing::drive(driver, view, std::move(work), r.interrupts, &r.last);
}

task<void> copy_into(queue_t& q, lease src, lease dst, designware::dma_completion& out) {
  out = co_await q.copy(std::move(src), std::move(dst));
}

template <class D>
task<void> send(D& d, lease buf, message msg, spi::completion& out) {
  out = co_await d.transfer(std::move(buf), msg);
}

} // namespace

TEST_CASE("rp1 dma: a copy within the SRAM, polled and by MSI") {
  for (const bool irqs : {false, true}) {
    rig r(irqs);
    REQUIRE(r.ready());
    auto ch0 = r.blk.claim(0, r.items(0));
    REQUIRE(ch0.has_value());
    queue_t q(std::move(*ch0), r.engine.clock);
    for (std::uint32_t i = 0; i < 1000; ++i)
      r.at(i)[0] = static_cast<std::byte>(i * 13 + 5);
    designware::dma_completion c;
    CHECK(run_queue(r, q, copy_into(q, r.buf(0, 1000), r.buf(4096, 1000), c)));
    CHECK(c.status.has_value());
    CHECK_EQ(c.transferred, 1000u);
    CHECK(std::memcmp(r.at(0), r.at(4096), 1000) == 0);
    // A second copy: by MSI only if the first one's vector was acknowledged.
    CHECK(run_queue(r, q, copy_into(q, r.buf(4096, 1000), r.buf(8192, 1000), c)));
    CHECK(c.status.has_value());
    CHECK(std::memcmp(r.at(0), r.at(8192), 1000) == 0);
    CHECK(r.clean());
    if (irqs) {
      CHECK_EQ(r.fx.rp1.msis_for(dma_vector), 2u);
      CHECK(r.last.irq_polls > 0u);
    }
  }
}

TEST_CASE("rp1 dma: the SRAM domain maps only its mapping, at the system address") {
  rig r;
  REQUIRE(r.ready());
  rp1::sram_domain& d = r.blk.domain();
  const auto a = d.translate(std::span<const std::byte>(r.sram() + 0x100, 16));
  REQUIRE(a.has_value());
  CHECK_EQ(a->value, rp1::system_sram_base + 0x100);
  std::array<std::byte, 16> outside{};
  CHECK(!d.translate(outside).has_value());
  CHECK(!d.translate(std::span<const std::byte>(r.sram() + rp1::sram_bytes - 8, 16)).has_value());
  rp1::sram_domain upper({r.sram() + 0x8000, 0x8000}, 0x8000);
  const auto b = upper.translate(std::span<const std::byte>(r.sram() + 0x8010, 4));
  REQUIRE(b.has_value());
  CHECK_EQ(b->value, rp1::system_sram_base + 0x8010);
  rp1::sram_domain too_far({r.sram(), 0x8000}, 0xc000); // past the SRAM's end
  CHECK(!too_far.translate(std::span<const std::byte>(r.sram(), 4)).has_value());
}

TEST_CASE("rp1 dma: a lease outside the SRAM is unaddressable, nothing moves") {
  rig r;
  REQUIRE(r.ready());
  auto ch0 = r.blk.claim(0, r.items(0));
  REQUIRE(ch0.has_value());
  queue_t q(std::move(*ch0), r.engine.clock);
  std::array<std::byte, 64> host{};
  lease outside = lease::borrow(std::span<std::byte>(host));
  outside.append(64);
  designware::dma_completion c;
  CHECK(run_queue(r, q, copy_into(q, std::move(outside), r.buf(0, 64), c)));
  CHECK_EQ(c.status.error_or(dma_error{}), dma_error::unaddressable);
  CHECK_EQ(r.engine.items_moved, 0u);
  CHECK(r.clean());
}

TEST_CASE("rp1 dma: start refuses a block that is not the DMA controller") {
  rig r(false, rp1::block_id::spi1);
  CHECK(r.started);
  CHECK(!r.block_started);
  CHECK_EQ(r.blk.start().error_or(dma_error{}), dma_error::unsupported);
}

TEST_CASE("rp1 dma: a dropped link ends a copy as fault") {
  rig r;
  REQUIRE(r.ready());
  auto ch0 = r.blk.claim(0, r.items(0));
  REQUIRE(ch0.has_value());
  queue_t q(std::move(*ch0), r.engine.clock);
  r.engine.fault[0].stall = true; // still running when the link drops
  designware::dma_completion c;
  bool dropped = false;
  engine_view ev{&r.engine, &r.fx.rp1, r.engine.clock};
  msi_view<engine_view> view{&ev, &r.fx.rp1, r.engine.clock};
  queue_driver driver{&q, &r, &view};
  struct dropper {
    queue_driver* d;
    rig* r;
    bool* dropped;
    bool poll() {
      if (r->engine.running(0) && !*dropped) {
        r->fx.rp1.link_down();
        *dropped = true;
      }
      return d->poll();
    }
    [[nodiscard]] time::instant next_due() const { return d->next_due(); }
  } drop{&driver, &r, &dropped};
  CHECK(designware::testing::drive(drop, view, copy_into(q, r.buf(0, 64), r.buf(256, 64), c)));
  CHECK(dropped);
  CHECK_EQ(c.status.error_or(dma_error{}), dma_error::fault);
  CHECK(r.blk.controller().stats().gone > 0u);
}

// --- SPI0 over DMA -------------------------------------------------------------------------

namespace {

// Answers each word with its complement.
class echo final : public spi::sim::target {
public:
  void select(const spi::device_config&, std::uint32_t) noexcept override { ++selects; }
  std::uint32_t exchange(std::uint32_t mosi) noexcept override {
    if (words < got.size())
      got[words] = mosi;
    ++words;
    return ~mosi;
  }
  void deselect() noexcept override { ++deselects; }
  std::array<std::uint32_t, 512> got{};
  unsigned words = 0, selects = 0, deselects = 0;
};

// The DMA rig with SPI0's model attached and the SPI block on two DMA channels.
struct spi_rig {
  explicit spi_rig(bool irqs) : dma(irqs), spi_dev(bus_model, dma.fx.rp1, rp1::block_id::spi0) {
    dma.port.spi = &bus_model;
    bus_model.hook_ctx = this;
    bus_model.on_irq = [](void* ctx, bool level) {
      static_cast<spi_rig*>(ctx)->dma.fx.rp1.set_source(spi0_vector, level);
    };
    bus_model.connect_native(0, target);
    auto tx = dma.blk.claim(0, dma.items(0));
    auto rx = dma.blk.claim(1, dma.items(1));
    REQUIRE(tx.has_value() && rx.has_value());
    rp1::peripheral<window> p = claim(dma.ch, rp1::block_id::spi0);
    const auto cfg = rp1::ssi_dma_for(p, std::span<std::byte>(dma.sram() + 1024, 8));
    REQUIRE(cfg.has_value());
    blk.emplace(std::move(p), dma.engine.clock,
                designware::ssi_config{.native_selects = 1, .interrupts = irqs},
                designware::no_gpio_selects{}, path_t(std::move(*tx), std::move(*rx), *cfg));
    if (irqs)
      routed = blk->route(msi_lines{}, msi_line).has_value();
    started = blk->start().has_value();
  }
  rig dma;
  ssi_model bus_model;
  dw_block<ssi_model> spi_dev;
  echo target;
  std::optional<spi_t> blk;
  bool routed = true, started = false;
};

// drive()'s sides for SPI over DMA: both models in lockstep, the engine's source followed;
// the SPI block's poll, then the DMA block's acknowledge.
struct spi_view {
  designware::testing::lockstep<axi_dmac_model, ssi_model>* sim;
  engine_view* ev;
  model* rp1;
  vclock& clock;
  unsigned seen = 0;
  [[nodiscard]] bool irq() const { return rp1->msi_count() != seen; }
  [[nodiscard]] time::instant next_due() { return sim->next_due(); }
  void advance_to(time::instant t) {
    sim->advance_to(t);
    ev->sync();
  }
};
struct spi_driver {
  spi_rig* bench;
  spi_view* view;
  bool poll() {
    view->seen = bench->dma.fx.rp1.msi_count();
    const bool any = bench->blk->poll();
    view->ev->sync();
    bench->dma.blk.acknowledge();
    return any;
  }
  [[nodiscard]] time::instant next_due() const { return bench->blk->next_due(); }
};

} // namespace

TEST_CASE("rp1 dma: SPI0 over DMA carries a native-select transfer past the FIFO, polled and "
          "by MSI") {
  for (const bool irqs : {false, true}) {
    spi_rig s(irqs);
    REQUIRE(s.dma.ready());
    REQUIRE(s.routed);
    REQUIRE(s.started);
    auto d = s.blk->attach({.chip_select = 0, .max_hz = 10'000'000});
    REQUIRE(d.has_value());
    lease buf = s.dma.buf(0, 200);
    for (std::uint32_t i = 0; i < 200; ++i)
      buf.bytes()[i] = static_cast<std::byte>(i + 1);
    designware::testing::lockstep<axi_dmac_model, ssi_model> sim(s.dma.engine, s.bus_model);
    engine_view ev{&s.dma.engine, &s.dma.fx.rp1, s.dma.engine.clock};
    spi_view view{&sim, &ev, &s.dma.fx.rp1, s.dma.engine.clock};
    view.seen = s.dma.fx.rp1.msi_count();
    spi_driver driver{&s, &view};
    spi::completion c;
    CHECK(designware::testing::drive(
        driver, view, send(*d, std::move(buf), message::exchange(200), c), irqs, &s.dma.last));
    CHECK(c.status.has_value());
    CHECK_EQ(c.transferred, 200u);
    CHECK_EQ(s.target.selects, 1u);
    CHECK_EQ(s.target.words, 200u);
    CHECK_EQ(s.target.got[199], 200u);
    CHECK_EQ(c.buffer.bytes()[199], std::byte{static_cast<std::uint8_t>(~200u)});
    CHECK_EQ(s.blk->controller().stats().dma, 1u);
    CHECK_EQ(s.bus_model.violations(), 0u);
    CHECK(s.dma.clean());
    if (irqs)
      CHECK(s.dma.fx.rp1.msis_for(dma_vector) > 0u);
  }
}
