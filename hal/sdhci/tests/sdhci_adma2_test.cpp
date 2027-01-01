// The SDHCI driver with ADMA2 (adma2.hpp) against the register model, whose controller reaches
// memory only through a DMA domain that copies what is mapped (bounce_dma.hpp): the block
// contract, long requests, the requests that go through the data port instead, ADMA errors, a
// transfer that ends early, cancellation and shutdown while the controller moves data, and a
// controller that does not stop. The model checks a store barrier before each command that
// starts DMA (VTR_BARRIER_TRACE).
#include "harness.hpp"

#include <vtr/sdio/testing/sim_io_card.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <utility>

using namespace vtr;
using namespace vtr::sdhci::testing;

namespace {
model::options capable() {
  model::options o;
  o.capabilities |= sdhci::bits::cap_adma2;
  return o;
}
struct fixture : basic_fixture<sd::card<dma_driver, exec::executor>, dma_driver> {
  explicit fixture(sd::testing::card_options co = {}, model::options mo = capable())
      : basic_fixture(co, mo) {}
};

// A request straight at the controller, of `blocks` blocks from the card's first.
struct raw : sd::request {
  bool done = false;
};
void prepare(raw& r, sd::data_direction way, std::uint32_t blocks, lease buffer) {
  const bool read = way == sd::data_direction::read;
  r.cmd = {read ? sd::cmd::read_multiple_block : sd::cmd::write_multiple_block, 0,
           sd::response_type::r1};
  r.data = way;
  r.blocks = blocks;
  r.buffer = std::move(buffer);
  r.on_complete = [](sd::request& q) noexcept { static_cast<raw&>(q).done = true; };
}
template <class Fixture>
void spin(Fixture& f, raw& r, int steps = 10'000) {
  for (int i = 0; i < steps && !r.done; ++i) {
    f.dev.step();
    f.drv.poll();
  }
}
// Submits a read of `blocks` and lets it move `moved` of them.
void start_read(fixture& f, raw& r, std::uint32_t blocks, unsigned moved) {
  prepare(r, sd::data_direction::read, blocks, f.buffer());
  f.drv.submit(r);
  const unsigned before = f.dev.dma_blocks;
  for (int i = 0; i < 100 && f.dev.dma_blocks < before + moved; ++i) {
    f.drv.poll();
    f.dev.step();
  }
  REQUIRE(f.dev.dma_blocks == before + moved);
  REQUIRE(!r.done);
}
} // namespace

TEST_CASE("sdhci: ADMA2 passes the block contract, and the data port is not used") {
  for (const char* name : io::testing::block_case_names)
    contract_case<fixture>(name);
  fixture f;
  REQUIRE(f.up);
  REQUIRE(f.write(8, 2, 0x31).status.has_value());
  CHECK_EQ(f.dev.dma_blocks, f.dev.blocks); // identification's too
  CHECK_EQ(f.drv.dma_stats().by_port, 0u);
}

TEST_CASE("sdhci: a request of 128 blocks takes two descriptors, and its order is kept") {
  fixture f;
  REQUIRE(f.up);
  for (int b = 0; b < 128; ++b)
    std::memset(f.sc.block(300 + b).data(), b + 1, 512);
  auto r = f.read(300, 128);
  REQUIRE(r.status.has_value());
  CHECK_EQ(r.buffer.size(), buf_size);
  bool all = true;
  for (int b = 0; b < 128; ++b)
    all &= r.buffer.bytes()[b * 512] == std::byte(b + 1) &&
           r.buffer.bytes()[b * 512 + 511] == std::byte(b + 1);
  CHECK(all);
  io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
  REQUIRE(f.run(fixture::write_into(f.card, 600, std::move(r.buffer), out)));
  REQUIRE(out.status.has_value());
  for (int b = 0; b < 128; ++b)
    all &= f.sc.block(600 + b)[511] == std::byte(b + 1);
  CHECK(all);
  CHECK_EQ(sdhci::adma2_table_bytes(buf_size), 16u);
}

TEST_CASE("sdhci: a read by ADMA2 goes after what the lease holds") {
  fixture f;
  REQUIRE(f.up);
  std::memset(f.sc.block(0).data(), 0x61, 1024);
  lease data = f.buffer();
  data.clear(64);
  std::memset(data.append(32).data(), 0x20, 32);
  raw r;
  prepare(r, sd::data_direction::read, 2, std::move(data));
  f.drv.submit(r);
  spin(f, r);
  REQUIRE(r.done && r.status.has_value());
  CHECK_EQ(r.buffer.size(), 32u + 1024u);
  CHECK(r.buffer.bytes()[31] == std::byte{0x20});
  CHECK(r.buffer.bytes()[32] == std::byte{0x61});
  CHECK(r.buffer.bytes()[32 + 1023] == std::byte{0x61});
}

// Each still moves its data, through the port.
TEST_CASE("sdhci: what ADMA2 cannot take goes through the data port") {
  const auto by_port = [](fixture& f, lease buffer, std::uint32_t blocks = 2) {
    REQUIRE(f.up);
    std::memset(f.sc.block(0).data(), 0x44, 512);
    const auto before = f.drv.dma_stats().by_port;
    const unsigned moved = f.dev.dma_blocks;
    raw r;
    prepare(r, sd::data_direction::read, blocks, std::move(buffer));
    const std::uint32_t held = r.buffer.size();
    f.drv.submit(r);
    spin(f, r, 100'000);
    REQUIRE(r.done && r.status.has_value());
    CHECK(r.buffer.bytes()[held] == std::byte{0x44});
    CHECK_EQ(f.drv.dma_stats().by_port, before + 1);
    CHECK_EQ(f.dev.dma_blocks, moved);
  };
  { // a controller without it
    fixture f({}, {});
    by_port(f, f.buffer());
  }
  { // an address that is not a multiple of 4
    fixture f;
    lease data = f.buffer();
    data.append(2);
    by_port(f, std::move(data));
  }
  { // a last, then a first, cache line shared with bytes that are not the lease's
    alignas(64) std::array<std::byte, 1024 + 64> memory{};
    fixture last, first;
    lease data = lease::borrow(std::span(memory).first(1024 + 32));
    data.append(32);
    by_port(last, std::move(data));
    by_port(first, lease::borrow(std::span(memory).subspan(32)));
  }
  { // more descriptors than the table holds
    fixture f;
    f.table_bytes = 8;
    REQUIRE(f.bring_up().has_value());
    f.sc.power_cycle();
    f.up = f.init().has_value();
    by_port(f, f.buffer(), 128);
  }
  { // no mapping for the data, or for the table
    for (int left : {0, 1}) {
      fixture f;
      f.dma.left = left;
      by_port(f, f.buffer());
    }
  }
  { // data that ends past the descriptor's 32 bits of address
    fixture f;
    f.dma.first = 0xffff'1000;
    by_port(f, f.buffer(), 128);
  }
  { // a table that does
    fixture f;
    f.dma.first = 0x1000'0000;
    f.dma.next = 0xffff'fff8;
    by_port(f, f.buffer(), 128);
  }
}

TEST_CASE("sdhci: an ADMA error is io_failure, counted with its status, and the next works") {
  fixture f;
  REQUIRE(f.up);
  f.dev.break_next_table = true;
  const auto c = f.read(3, 4);
  REQUIRE(!c.status.has_value());
  CHECK(c.status.error() == io::error::io_failure);
  CHECK_EQ(f.drv.dma_stats().errors, 1u);
  CHECK_EQ(f.drv.dma_stats().last_error, 1u); // the fetch of a descriptor
  CHECK_EQ(f.drv.stats().other_errors, 1u);
  CHECK_EQ(f.dma.maps.size(), 0u);
  CHECK(f.read(3, 4).status.has_value());
}

TEST_CASE("sdhci: a DMA that ends with blocks left is not a success") {
  fixture f;
  REQUIRE(f.up);
  for (auto way : {sd::data_direction::read, sd::data_direction::write}) {
    raw r;
    lease data = f.buffer();
    if (way == sd::data_direction::write)
      data.append(4 * 512);
    prepare(r, way, 4, std::move(data));
    f.dev.end_transfer_after = 2;
    f.drv.submit(r);
    spin(f, r);
    REQUIRE(r.done);
    REQUIRE(!r.status.has_value());
    CHECK(r.status.error() == io::error::io_failure);
    CHECK_EQ(r.buffer.size(), way == sd::data_direction::write ? 4u * 512u : 0u);
    f.sc.power_cycle();
    REQUIRE(f.init().has_value());
  }
  CHECK_EQ(f.drv.stats().data_errors, 2u);
}

TEST_CASE("sdhci: a read canceled while DMA moves it is stopped before its lease goes back") {
  fixture f;
  REQUIRE(f.up);
  io::cancel_source src;
  raw r;
  r.token = src.token();
  start_read(f, r, 64, 3);
  CHECK_EQ(f.dma.maps.size(), 2u); // the data and the table
  src.request_cancel();
  f.drv.poll();
  REQUIRE(r.done);
  CHECK(r.status.error() == io::error::canceled);
  CHECK(!r.buffer.empty());
  CHECK_EQ(r.buffer.size(), 0u);
  CHECK(!f.dev.dat_busy());
  CHECK_EQ(f.dma.maps.size(), 0u);
}

TEST_CASE("sdhci: shutdown stops the DMA and gives the lease back") {
  fixture f;
  REQUIRE(f.up);
  raw r;
  start_read(f, r, 64, 3);
  f.drv.shutdown();
  REQUIRE(r.done);
  CHECK(r.status.error() == io::error::closed);
  CHECK(!r.buffer.empty());
  CHECK(!f.dev.dat_busy());
  CHECK_EQ(f.dma.maps.size(), 0u);
}

// The reset that should stop the DMA never finishes, and the controller goes on writing.
TEST_CASE("sdhci: a controller that does not stop keeps the lease until init resets it") {
  for (const bool by_cancel : {true, false}) {
    fixture rig;
    REQUIRE(rig.up);
    io::cancel_source src;
    raw running;
    running.token = src.token();
    start_read(rig, running, 64, 3);
    raw next;
    prepare(next, sd::data_direction::read, 1, rig.buffer());
    rig.drv.submit(next);
    rig.dev.resets_stick = true;
    if (by_cancel) {
      src.request_cancel();
      rig.drv.poll();
    } else {
      rig.drv.shutdown();
    }
    REQUIRE(running.done);
    CHECK(running.status.error() == (by_cancel ? io::error::canceled : io::error::closed));
    CHECK(running.buffer.empty());
    CHECK_EQ(rig.drv.dma_stats().kept, 1u);
    CHECK_EQ(rig.dma.maps.size(), 2u);
    CHECK(!rig.drv.ready());
    // It writes on, into memory that is still its own, and nobody is told of the end.
    const unsigned before = rig.dev.dma_blocks;
    for (int i = 0; i < 200; ++i)
      rig.dev.step();
    CHECK_EQ(rig.dev.dma_blocks, before + 61);
    CHECK((rig.dev.s.peek(sdhci::reg::interrupt_status::offset) &
           sdhci::bits::int_transfer_complete) != 0);
    CHECK(!rig.dev.irq());
    rig.drv.poll();
    REQUIRE(next.done);
    CHECK(next.status.error() == io::error::closed);
    next.buffer = {};
    CHECK_EQ(rig.buffers_free(), buf_count - 1); // the kept one is out
    CHECK(!rig.bring_up().has_value());          // still stuck
    CHECK_EQ(rig.buffers_free(), buf_count - 1);
    rig.dev.resets_stick = false;
    REQUIRE(rig.bring_up().has_value());
    CHECK_EQ(rig.buffers_free(), buf_count);
    CHECK_EQ(rig.dma.maps.size(), 0u);
    rig.sc.power_cycle();
    REQUIRE(rig.init().has_value());
    CHECK(rig.read(1).status.has_value());
  }
}

TEST_CASE("sdhci: a host destroyed with a DMA that did not stop never releases the lease") {
  static int released;
  released = 0;
  sd::testing::sim_card sc;
  model dev(sc, capable());
  bounce_dma dma;
  dev.memory = &dma;
  alignas(8) std::array<std::byte, 16> table{};
  sim::world world;
  sim::virtual_clock clock{world};
  alignas(64) std::array<std::byte, 1024> mem{};
  raw r;
  {
    dma_driver drv;
    REQUIRE(drv.init(dma_bus(dev.bus(), dma, table), time::clock_ref(clock)).has_value());
    prepare(r, sd::data_direction::read, 2,
            lease(mem.data(), 1024, [](void*, std::byte*) noexcept { ++released; }, nullptr));
    drv.submit(r);
    drv.poll(); // the command is written: the controller has the table
    dev.resets_stick = true;
  }
  REQUIRE(r.done);
  CHECK(r.buffer.empty());
  CHECK_EQ(released, 0);
  CHECK_EQ(dma.maps.size(), 2u);
}

TEST_CASE("sdhci: ADMA2 with an SDIO card: blocks of 4n bytes by DMA, others by the port") {
  using io_model = sdhci::testing::sim_sdhci<sdio::testing::sim_io_card>;
  using io_bus = sdhci::sdio_slot<sdhci::adma2<io_model::space::bus_type, bounce_dma>>;
  static_assert(sdhci::host<io_bus>::takes_sdio && sdhci::host<io_bus>::takes_dma);
  sdio::testing::sim_io_card card;
  io_model dev(card, capable());
  bounce_dma dma;
  dev.memory = &dma;
  alignas(8) std::array<std::byte, 16> table{};
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  sdhci::host<io_bus> drv;
  REQUIRE(drv.init(io_bus({dev.bus(), dma, table}), time::clock_ref(clock)).has_value());
  sdio::bus<sdhci::host<io_bus>> bus(ex, drv);
  struct hook_t : detached_hook {
    bool done = false;
  };
  const auto run = [&](auto op) {
    hook_t hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    struct body {
      static task<void> go(decltype(op) work) { (void)co_await std::move(work); }
    };
    start_detached(body::go(std::move(op)), &hook);
    struct controller {
      decltype(dev)& model;
      bool poll() noexcept { return model.step(); }
    } controller{dev};
    for (int spins = 0; !hook.done; ++spins) {
      REQUIRE(spins < 1'000'000);
      if (!exec::turn(ex, controller, drv) && !hook.done)
        world.wait(std::min(ex.next_timer(), drv.next_deadline()));
    }
  };
  run(bus.start());
  auto one = bus.function(1);
  run(one.enable({}));
  const auto sent = [&](std::uint32_t size) {
    alignas(4) std::array<std::byte, 64> mem{};
    std::fill_n(mem.begin(), size, std::byte(size));
    lease data = lease::borrow(std::span(mem));
    data.commit(size);
    run(one.write(0x100, sdio::addressing::counting, std::move(data)));
    CHECK_EQ(card.functions[1].memory[0x100 + size - 1], size);
  };
  const auto by_port = drv.dma_stats().by_port;
  sent(8);
  CHECK_EQ(dev.dma_blocks, 1u);
  CHECK_EQ(drv.dma_stats().by_port, by_port);
  sent(7);
  CHECK_EQ(dev.dma_blocks, 1u);
  CHECK_EQ(drv.dma_stats().by_port, by_port + 1);
  drv.shutdown();
  CHECK(dev.violations.empty());
  CHECK_EQ(dma.mismatched, 0u);
}
