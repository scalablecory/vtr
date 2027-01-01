// What sdhci_test and sdhci_adma2_test share: a fixture with the card driver over the SDHCI
// driver over the register model (sim_sdhci.hpp) and the simulated card. Its helpers run one
// operation to completion, and return what the card driver threw as a status. It is also the
// block contract's fixture. On destruction it checks that the model saw no access the hardware
// would refuse, and that no rule of the controller, the card or the DMA domain was broken.
#pragma once

#include <array>
#include <cstdio>
#include <cstring>
#include <span>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/testing/block_contract.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sd/card.hpp>
#include <vtr/sd/high_speed.hpp>
#include <vtr/sdhci/adma2.hpp>
#include <vtr/sdhci/testing/bounce_dma.hpp>
#include <vtr/sdhci/testing/sim_sdhci.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

namespace vtr::sdhci::testing {

using model = sim_sdhci<>;
using model_bus = model::space::bus_type;
using driver = sdhci::host<model_bus>;
using dma_bus = sdhci::adma2<model_bus, bounce_dma>;
using dma_driver = sdhci::host<dma_bus>;

inline constexpr std::uint32_t buf_size = 65536; // two ADMA2 descriptors
inline constexpr std::uint32_t buf_count = 8;
struct aligned_pool {
  alignas(4096) std::byte memory[buffer_pool::memory_required(buf_size, buf_count)];
  buffer_pool pool{memory, buf_size, buf_count};
};

// The card throws its failures (decision 0096): the helpers below return a thrown
// failure's code as the status, with an empty buffer, and record its kind here
// (thrown::none: nothing thrown).
using io::testing::thrown;
inline thrown last_thrown = thrown::none;
template <class Op>
task<void> settle(Op op, io::completion<std::size_t>& out) {
  last_thrown = thrown::none;
  try {
    out = co_await std::move(op);
  } catch (const vtr::failure& e) {
    out = {std::unexpected(e.code()), {}};
    last_thrown = io::testing::kind_of(e);
  }
}

template <class Card, class Driver = driver>
struct basic_fixture {
  explicit basic_fixture(sd::testing::card_options co = {}, model::options mo = {},
                         sdhci::options o = {}, bool start = true)
      : sc(co), dev(sc, mo), card(drv, ex) {
    dev.memory = &dma;
    auto r = bring_up(o);
    ok = r.has_value();
    if (!ok)
      err = r.error();
    if (ok && start)
      up = init().has_value();
  }
  ~basic_fixture() {
    drv.shutdown();
    for (const char* v : dev.violations)
      std::fprintf(stderr, "  the driver broke a controller rule: %s\n", v);
    for (const char* v : sc.violations)
      std::fprintf(stderr, "  the driver broke a card rule: %s\n", v);
    CHECK(dev.violations.empty());
    CHECK(sc.violations.empty());
    if (dev.s.faults() != 0)
      std::fprintf(stderr, "  register fault at 0x%x (kind %d, size %u, write %d)\n",
                   dev.s.first_fault().offset, static_cast<int>(dev.s.first_fault().kind),
                   dev.s.first_fault().size, static_cast<int>(dev.s.first_fault().write));
    CHECK_EQ(dev.s.faults(), 0u);
    CHECK_EQ(dma.maps.size(), 0u);
    CHECK_EQ(dma.mismatched, 0u);
  }
  basic_fixture(const basic_fixture&) = delete;
  basic_fixture& operator=(const basic_fixture&) = delete;

  sd::testing::sim_card sc;
  model dev;
  bounce_dma dma; // a dma_driver's memory, and its descriptor table
  alignas(8) std::array<std::byte, adma2_table_bytes(buf_size)> table{};
  std::size_t table_bytes = table.size(); // what the driver is given of it
  aligned_pool buffers;
  Driver drv;
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  Card card;
  bool ok = false, up = false;
  sdhci::init_error err{};

  std::expected<void, sdhci::init_error> bring_up(sdhci::options o = {}) {
    if constexpr (Driver::takes_dma)
      return drv.init(dma_bus(dev.bus(), dma, std::span(table).first(table_bytes)),
                      time::clock_ref(clock), o);
    else
      return drv.init(dev.bus(), time::clock_ref(clock), o);
  }

  using device_type = Card;
  Card& device() { return card; }
  lease buffer() { return buffers.pool.try_acquire(); }
  std::size_t buffers_free() { return buffers.pool.available(); }
  void lose_unflushed() {}
  void fail_device() { dev.remove_card(); } // every request: not_connected

  // The loop that programs run, with the model in it. False when `t` had not ended after `limit`.
  bool run(task<void> t, time::duration limit = time::seconds(60)) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    struct controller {
      model& dev;
      time::instant end;
      bool poll() noexcept { return dev.step(); }
      [[nodiscard]] time::instant next_deadline() const noexcept { return end; }
    } controller{dev, world.now() + limit};
    int asked = 0;
    const auto over = [&] {
      return hook.done || world.now() >= controller.end || ++asked > 8'000'000;
    };
    exec::event_loop(ex, over, world, controller, drv);
    return hook.done;
  }
  static task<void> init_into(Card& c, io::result<void>& out) { out = co_await c.init({}); }
  io::result<void> init() {
    io::result<void> out = std::unexpected(io::error::closed);
    REQUIRE(run(init_into(card, out)));
    return out;
  }
  static task<void> read_into(Card& c, std::uint64_t lba, std::uint32_t n, lease buf,
                              io::cancel_token t, io::completion<std::size_t>& out) {
    co_await settle(c.read_blocks(lba, n, std::move(buf), t), out);
  }
  io::completion<std::size_t> read(std::uint64_t lba, std::uint32_t n = 1) {
    io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
    REQUIRE(run(read_into(card, lba, n, buffer(), {}, out)));
    return out;
  }
  static task<void> write_into(Card& c, std::uint64_t lba, lease data,
                               io::completion<std::size_t>& out) {
    co_await settle(c.write_blocks(lba, std::move(data)), out);
  }
  io::completion<std::size_t> write(std::uint64_t lba, std::uint32_t n, std::uint8_t v) {
    lease data = buffer();
    std::memset(data.append(n * 512).data(), v, n * 512);
    io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
    REQUIRE(run(write_into(card, lba, std::move(data), out)));
    return out;
  }
};

template <class Fixture>
void contract_case(const char* name, sd::testing::card_options o = {}, model::options mo = {}) {
  Fixture f(o, mo);
  REQUIRE(f.up);
  const auto r = io::testing::run_block_case(f, name);
  if (!r.ok())
    std::fprintf(stderr, "  block contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                 r.expr);
  CHECK(r.ok());
}

} // namespace vtr::sdhci::testing
