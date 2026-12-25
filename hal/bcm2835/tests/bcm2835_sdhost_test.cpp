// The SDHOST driver against its register model (sdhost_model.hpp) with the simulated card
// behind it: the card driver and the shared block contract over it, each error the block
// reports, each bound and what it leaves behind, a poll() that comes late and a FIFO that
// loses words, cancellation in each phase, and the card's pins. Every fixture checks on
// destruction that the model saw no access or order the block's drivers avoid, and no card
// rule broken.
#include "thrown_by.hpp"

#include <vtr/bcm2835/gpio.hpp>
#include <vtr/bcm2835/pins.hpp>
#include <vtr/bcm2835/testing/gpio_model.hpp>
#include <vtr/bcm2835/testing/sdhost_model.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/testing/block_contract.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sd/card.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using bcm2835::testing::overrun;
using bcm2835::testing::sdhost_model;
namespace sregs = bcm2835::sdhost_regs;

namespace {

using driver = bcm2835::sdhost<sdhost_model::space::bus_type>;
using card_type = sd::card<driver, exec::executor>;
constexpr std::uint32_t core_hz = 250'000'000;
constexpr std::uint32_t buffer_bytes = 32768, buffer_count = 8;

struct aligned_pool {
  alignas(4096) std::byte memory[buffer_pool::memory_required(buffer_bytes, buffer_count)];
  buffer_pool pool{memory, buffer_bytes, buffer_count};
};

// A request handed to the driver itself, without the card driver.
struct bare_request : sd::request {
  bool done = false;
  bare_request(std::uint8_t index, std::uint32_t argument, sd::response_type answer) {
    cmd = {index, argument, answer};
    on_complete = [](sd::request& r) noexcept { static_cast<bare_request&>(r).done = true; };
  }
  io::error error() const {
    REQUIRE(done);
    REQUIRE(!status.has_value());
    return status.error();
  }
};

struct fixture {
  explicit fixture(sd::testing::card_options options = {}, bool start = true)
      : slot(options), dev(slot), card(host, ex) {
    host.init(dev.bus(), time::clock_ref(clock), {.core_hz = core_hz});
    if (start)
      up = init().has_value();
  }
  ~fixture() {
    host.shutdown();
    for (const char* v : dev.violations)
      std::fprintf(stderr, "  the driver broke a rule of the block: %s\n", v);
    for (const char* v : slot.violations)
      std::fprintf(stderr, "  the driver broke a card rule: %s\n", v);
    CHECK(dev.violations.empty());
    CHECK(slot.violations.empty());
    CHECK_EQ(dev.registers.faults(), 0u);
  }
  fixture(const fixture&) = delete;
  fixture& operator=(const fixture&) = delete;

  sd::testing::sim_card slot;
  sdhost_model dev;
  sim::world world;
  sim::virtual_clock clock{world};
  driver host;
  exec::executor ex{time::clock_ref(clock)};
  card_type card;
  aligned_pool buffers;
  bool up = false;
  unsigned steps_per_poll = 1; // of the block between two poll()s
  using device_type = card_type;
  card_type& device() { return card; }
  lease buffer() { return buffers.pool.try_acquire(); }
  std::size_t buffers_free() { return buffers.pool.available(); }
  void lose_unflushed() {}
  void fail_device() { slot.removed = true; }

  // One pass of a composition's loop. The block's steps take a microsecond each. With
  // nothing to do the loop sleeps to the next timer.
  bool pass(time::instant end) {
    bool progress = ex.fire_timers() > 0;
    progress |= ex.run_ready(64) > 0;
    for (unsigned i = 0; i < steps_per_poll; ++i)
      progress |= dev.step();
    progress |= host.poll();
    if (progress) {
      world.wait(world.now() + time::microseconds(1));
      return true;
    }
    const time::instant due = ex.next_timer();
    if (due > end)
      return false;
    world.wait(due);
    return true;
  }
  bool run(task<void> work, time::duration limit = time::seconds(60)) {
    struct hook_type : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_type*>(h)->done = true; };
    start_detached(std::move(work), &hook);
    const time::instant end = world.now() + limit;
    for (int passes = 0; !hook.done; ++passes)
      if (passes > 5'000'000 || !pass(end))
        return false;
    return true;
  }
  // Polls and steps, a microsecond a turn, until `r` is done or `limit` has passed.
  bool finish(bare_request& r, time::duration limit = time::seconds(2)) {
    const time::instant end = world.now() + limit;
    while (!r.done && world.now() < end) {
      for (unsigned i = 0; i < steps_per_poll; ++i)
        dev.step();
      host.poll();
      world.wait(world.now() + time::microseconds(1));
    }
    return r.done;
  }

  static task<void> init_into(card_type& c, io::result<void>& out) { out = co_await c.init({}); }
  io::result<void> init() {
    io::result<void> out = std::unexpected(io::error::closed);
    REQUIRE(run(init_into(card, out)));
    return out;
  }
  template <class Op>
  static task<void> settle(Op op, io::completion<std::size_t>& out) {
    try {
      out = co_await std::move(op);
    } catch (const vtr::failure& e) {
      out = {std::unexpected(e.code()), {}};
    }
  }
  static task<void> read_into(card_type& c, std::uint64_t lba, std::uint32_t n, lease mem,
                              io::cancel_token t, io::completion<std::size_t>& out) {
    co_await settle(c.read_blocks(lba, n, std::move(mem), t), out);
  }
  static task<void> write_into(card_type& c, std::uint64_t lba, lease mem,
                               io::completion<std::size_t>& out) {
    co_await settle(c.write_blocks(lba, std::move(mem)), out);
  }
  io::completion<std::size_t> read(std::uint64_t lba, std::uint32_t n = 1) {
    io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
    REQUIRE(run(read_into(card, lba, n, buffer(), {}, out)));
    return out;
  }
  io::completion<std::size_t> write(std::uint64_t lba, std::uint32_t n, std::uint8_t value) {
    lease mem = buffer();
    std::memset(mem.append(n * 512).data(), value, n * 512);
    io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
    REQUIRE(run(write_into(card, lba, std::move(mem), out)));
    return out;
  }
  // Blocks whose bytes tell where each belongs.
  void fill(std::uint64_t lba, std::uint32_t n) {
    for (std::uint32_t b = 0; b < n; ++b)
      for (std::uint32_t i = 0; i < 512; ++i)
        slot.block(lba + b)[i] = pattern(b, i);
  }
  static std::byte pattern(std::uint32_t block, std::uint32_t i) {
    return static_cast<std::byte>((i * 7) ^ (i >> 5) ^ (block * 59));
  }
  static bool holds_pattern(std::span<const std::byte> got, std::uint32_t n) {
    if (got.size() != std::size_t{n} * 512)
      return false;
    for (std::size_t i = 0; i < got.size(); ++i)
      if (got[i] != pattern(static_cast<std::uint32_t>(i / 512), i % 512))
        return false;
    return true;
  }
  io::error read_error(std::uint64_t lba, std::uint32_t n) {
    const auto c = read(lba, n);
    REQUIRE(!c.status.has_value());
    return c.status.error();
  }
  // The block and the card work after a failure, with no reset of the block in between.
  void still_works() {
    fill(40, 3);
    const auto c = read(40, 3);
    REQUIRE(c.status.has_value());
    CHECK(holds_pattern(c.buffer.bytes(), 3));
  }
};

// A request without the card driver reads `mem` from the card's sending state.
bare_request read_of(std::span<std::byte> mem, std::uint32_t blocks) {
  bare_request r(sd::cmd::read_multiple_block, 0, sd::response_type::r1);
  r.data = sd::data_direction::read;
  r.blocks = blocks;
  r.buffer = lease::borrow(mem);
  return r;
}

void contract(sd::testing::card_options options) {
  for (const char* name : io::testing::block_case_names) {
    fixture f(options);
    REQUIRE(f.up);
    const auto result = io::testing::run_block_case(f, name);
    if (!result.ok())
      std::fprintf(stderr, "  block contract case %s failed at line %d: %s\n", result.suite_case,
                   result.line, result.expr);
    CHECK(result.ok());
  }
}

} // namespace

// --- bring-up ------------------------------------------------------------------------------

TEST_CASE("sdhost: the divisor gives the fastest clock that is not above what was asked") {
  using bcm2835::sdhost_divider;
  CHECK_EQ(*sdhost_divider(core_hz, 400'000), 623u); // Linux's own example
  CHECK_EQ(*sdhost_divider(core_hz, 25'000'000), 8u);
  CHECK_EQ(*sdhost_divider(core_hz, 26'000'000), 8u); // 250 / 9 would be 27.8 MHz
  CHECK_EQ(*sdhost_divider(core_hz, 200'000'000), 0u);
  CHECK_EQ(*sdhost_divider(400'000 * 2049u, 400'000), 0x7ffu);
  CHECK(!sdhost_divider(400'000 * 2049u + 1, 400'000));
  CHECK(!sdhost_divider(core_hz, 0));
}

TEST_CASE("sdhost: init refuses a core clock it cannot divide, and does not run") {
  using bcm2835::error;
  sd::testing::sim_card slot;
  sdhost_model dev(slot);
  sim::world world;
  sim::virtual_clock clock{world};
  driver host;
  for (std::uint32_t bad : {0u, 400'000u * 2049u + 1}) {
    const auto why = bcm2835::testing::thrown_by<vtr::invalid_argument>(
        [&] { host.init(dev.bus(), time::clock_ref(clock), {.core_hz = bad}); });
    REQUIRE(why.has_value());
    CHECK(*why == error::bad_config);
    CHECK(!host.ready());
  }
  CHECK_EQ(dev.registers.writes(), 0u);
}

TEST_CASE("sdhost: the power bit is off and on for power_settle each before a command") {
  fixture f({}, false);
  bare_request idle(sd::cmd::go_idle_state, 0, sd::response_type::none);
  f.host.submit(idle);
  const time::instant start = f.world.now();
  CHECK(f.host.poll()); // it asks to be called again: no interrupt announces the end
  CHECK(!f.dev.powered());
  // Two polls each time: the one that ends a pause does not start a command yet.
  const auto polls_at = [&](time::duration after) {
    f.world.wait(start + after);
    f.host.poll();
    f.host.poll();
  };
  polls_at(driver::power_settle - time::microseconds(1));
  CHECK(!f.dev.powered());
  polls_at(driver::power_settle);
  CHECK(f.dev.powered());
  polls_at(driver::power_settle * 2 - time::microseconds(1));
  CHECK_EQ(f.dev.commands, 0u);
  polls_at(driver::power_settle * 2);
  CHECK_EQ(f.dev.commands, 1u);
  REQUIRE(f.finish(idle));
  CHECK(idle.status.has_value());
  CHECK_EQ(f.dev.divider(), 623u);
  CHECK_EQ(f.dev.timeout_clocks(), 200'000u); // 500 ms at 400 kHz
  CHECK(!f.dev.four_bit());
}

TEST_CASE("sdhost: an SDHC card comes up: 4 bits, 25 MHz, its registers whole") {
  fixture f;
  REQUIRE(f.up);
  CHECK(f.card.info().high_capacity);
  CHECK_EQ(f.card.info().blocks, 4096u);
  CHECK_EQ(f.card.info().clock_hz, 25'000'000u);
  CHECK_EQ(f.dev.divider(), 8u);
  CHECK_EQ(f.dev.timeout_clocks(), 12'500'000u);
  CHECK(f.dev.four_bit());
  const auto id = sd::parse_cid(f.card.info().cid);
  CHECK(std::string_view(id.product, 5) == "SDSIM");
  CHECK_EQ(id.serial, 0x12345678u);
}

TEST_CASE("sdhost: a CRC7 error on R3, which carries no CRC, is none") {
  fixture f({}, false);
  f.dev.r3_reports_crc7 = true;
  CHECK(f.init().has_value());
  CHECK_EQ(f.host.stats().command_errors, 0u);
}

TEST_CASE("sdhost: the clock and the width are refused when they cannot be had") {
  fixture f;
  REQUIRE(f.up);
  CHECK(!f.host.set_clock(0));
  CHECK(!f.host.set_clock(100'000)); // 250 MHz / 2049 is 122 kHz
  CHECK(!f.host.set_bus_width(8));
  f.host.shutdown();
  CHECK(!f.host.set_clock(400'000));
  CHECK(!f.host.set_bus_width(4));
  CHECK(!f.host.card_present());
}

// --- the contract ---------------------------------------------------------------------------

TEST_CASE("sdhost: SDHC passes the block contract") { contract({}); }

TEST_CASE("sdhost: SDSC passes the block contract") { contract({.high_capacity = false}); }

TEST_CASE("sdhost: a transfer that ends in the block's waiting state is released") {
  fixture f;
  REQUIRE(f.up);
  f.dev.waits_after_data = true;
  f.fill(100, 4);
  const auto r = f.read(100, 4);
  REQUIRE(r.status.has_value());
  CHECK(fixture::holds_pattern(r.buffer.bytes(), 4));
  REQUIRE(f.write(200, 2, 0x5a).status.has_value());
  CHECK(f.slot.block(201)[511] == std::byte{0x5a});
  CHECK_EQ(f.host.stats().resets, 0u);
}

TEST_CASE("sdhost: a loop that sleeps when poll() has nothing to do still reads") {
  fixture f;
  REQUIRE(f.up);
  // The block stops between two blocks until the driver has been told by its interrupt:
  // a sleep there is what poll() allows, and only there.
  f.fill(0, 2);
  std::array<std::byte, 1024> mem{};
  auto r = read_of(mem, 2);
  f.host.submit(r);
  bool line_low_wait = false;
  for (int i = 0; i < 10'000 && !r.done; ++i) {
    if (!f.host.poll() && !r.done) {
      CHECK(!f.dev.irq()); // nothing pending is slept on
      line_low_wait = true;
      for (int k = 0; k < 100 && !f.dev.irq(); ++k)
        f.dev.step();
      CHECK(f.dev.irq()); // and the interrupt ends the sleep
    }
    f.dev.step();
  }
  REQUIRE(r.done);
  CHECK(r.status.has_value());
  CHECK(line_low_wait);
}

TEST_CASE("sdhost: a block too small for the FIFO's interrupt is never slept on") {
  fixture f;
  REQUIRE(f.up);
  std::array<std::byte, 8> mem{}; // as the SCR's: two words, below the threshold
  auto r = read_of(mem, 1);
  r.block_size = 8;
  f.host.submit(r);
  for (int i = 0; i < 10'000 && !r.done; ++i) {
    f.host.poll();
    if (!r.done)
      CHECK(f.host.poll()); // nothing moved, and no interrupt will come: call again
    f.dev.step();
  }
  REQUIRE(r.done);
  CHECK(r.status.has_value());
}

// --- errors the block reports --------------------------------------------------------------

TEST_CASE("sdhost: a command without an answer is timed_out") {
  fixture f;
  REQUIRE(f.up);
  f.slot.no_answer.insert(sd::cmd::read_multiple_block);
  CHECK(f.read_error(1, 2) == io::error::timed_out);
  CHECK(f.host.stats().command_timeouts >= 1u);
  f.slot.no_answer.clear();
  f.still_works();
  CHECK_EQ(f.host.stats().resets, 0u);
}

TEST_CASE("sdhost: a bad CRC on a response is io_failure") {
  fixture f;
  REQUIRE(f.up);
  f.slot.response_crc_errors = 1;
  CHECK(f.read_error(2, 1) == io::error::io_failure);
  CHECK_EQ(f.host.stats().command_errors, 1u);
  f.still_works();
}

TEST_CASE("sdhost: FAIL without a reason in the status is io_failure") {
  fixture f;
  REQUIRE(f.up);
  f.dev.fail_without_reason = true;
  bare_request status(sd::cmd::send_status, std::uint32_t{f.card.info().rca} << 16,
                      sd::response_type::r1);
  f.host.submit(status);
  REQUIRE(f.finish(status));
  CHECK(status.error() == io::error::io_failure);
  CHECK_EQ(f.host.stats().command_errors, 1u);
  f.still_works();
}

TEST_CASE("sdhost: a bad CRC on data is io_failure, in any block and either way") {
  fixture f;
  REQUIRE(f.up);
  f.slot.data_crc_errors = 1;
  CHECK(f.read_error(10, 4) == io::error::io_failure);
  CHECK_EQ(f.host.stats().data_errors, 1u);
  f.still_works();
  f.slot.data_crc_errors = 1;
  CHECK(f.read_error(10, 1) == io::error::io_failure); // the last block: after every word
  CHECK_EQ(f.host.stats().data_errors, 2u);
  f.still_works();
  f.slot.data_crc_errors = 1;
  const auto w = f.write(20, 1, 7);
  REQUIRE(!w.status.has_value());
  CHECK(w.status.error() == io::error::io_failure);
  CHECK_EQ(f.host.stats().data_errors, 3u);
  CHECK(f.write(20, 2, 8).status.has_value());
  CHECK_EQ(f.host.stats().resets, 0u);
}

TEST_CASE("sdhost: a card that sends no data is timed_out") {
  fixture f;
  REQUIRE(f.up);
  f.slot.data_stalls = 1;
  CHECK(f.read_error(5, 2) == io::error::timed_out);
  CHECK_EQ(f.host.stats().data_timeouts, 1u);
  CHECK(f.slot.state() == sd::card_state::tran);
  f.still_works();
}

TEST_CASE("sdhost: a card taken out answers nothing: timed_out") {
  fixture f;
  REQUIRE(f.up);
  f.slot.removed = true;
  CHECK(f.read_error(1, 1) == io::error::timed_out);
  CHECK(f.host.card_present()); // the block has no card detect
}

// As the Raspberry Pi kernel's driver says of the block: no error for an empty slot.
TEST_CASE("sdhost: a card taken out whose block reports no error is no successful transfer") {
  for (const std::uint32_t blocks : {1u, 4u}) {
    fixture f;
    REQUIRE(f.up);
    f.fill(1, blocks);
    f.slot.removed = f.slot.empty_reads_zero = true;
    CHECK(f.read_error(1, blocks) == io::error::io_failure);
    CHECK(f.read_error(1, blocks) == io::error::not_found); // looked for, and gone
    CHECK(!f.write(1, blocks, 0x5a).status.has_value());
  }
}

// --- late polls and lost words ---------------------------------------------------------------

TEST_CASE("sdhost: a late poll costs only time when the block waits for room") {
  fixture f;
  REQUIRE(f.up);
  f.steps_per_poll = 64; // several FIFOs' worth of the card's time
  f.fill(300, 8);
  const auto r = f.read(300, 8);
  REQUIRE(r.status.has_value());
  CHECK(fixture::holds_pattern(r.buffer.bytes(), 8));
  CHECK_EQ(f.dev.deepest, 16u); // it was full
  CHECK_EQ(f.dev.lost_words, 0u);
}

TEST_CASE("sdhost: words the block loses and reports fail the request") {
  fixture f;
  REQUIRE(f.up);
  f.dev.on_overrun = overrun::loses_and_says;
  f.steps_per_poll = 64;
  f.fill(300, 8);
  CHECK(f.read_error(300, 8) == io::error::io_failure);
  CHECK(f.dev.lost_words > 0u);
  CHECK_EQ(f.host.stats().fifo_errors, 1u);
  f.steps_per_poll = 1;
  f.still_works();
}

TEST_CASE("sdhost: words the block loses and keeps quiet about fail the request too") {
  for (std::uint32_t blocks : {1u, 8u}) {
    fixture f;
    REQUIRE(f.up);
    f.dev.on_overrun = overrun::loses_silently;
    f.steps_per_poll = 8; // some words come, some are lost
    f.fill(0, blocks);
    std::vector<std::byte> mem(blocks * 512);
    bare_request r = read_of(mem, blocks);
    f.host.submit(r);
    const time::instant start = f.world.now();
    REQUIRE(f.finish(r));
    CHECK(f.dev.lost_words > 0u);
    CHECK(r.error() == io::error::io_failure);
    CHECK(r.buffer.size() < blocks * 512u); // and nothing says that it is whole
    CHECK(f.world.now() - start < driver::wait_limit + time::milliseconds(50));
    CHECK_EQ(f.host.stats().fifo_errors, 1u);
    CHECK_EQ(f.host.stats().limits, 1u);
  }
}

TEST_CASE("sdhost: words left in the FIFO do not shift the next read") {
  fixture f;
  REQUIRE(f.up);
  f.dev.push(0x1111'1111);
  f.dev.push(0x2222'2222);
  f.still_works();
}

TEST_CASE("sdhost: words past the request's last fail it") {
  fixture f;
  REQUIRE(f.up);
  f.dev.extra_words = 2;
  CHECK(f.read_error(7, 1) == io::error::io_failure);
  CHECK_EQ(f.host.stats().fifo_errors, 1u);
  f.still_works();
}

// --- bounds, and what each leaves behind ------------------------------------------------------

TEST_CASE("sdhost: a command that never ends fails at command_limit, and the block is reset") {
  fixture f;
  REQUIRE(f.up);
  f.dev.new_sticks = true;
  const unsigned resets = f.dev.resets;
  bare_request status(sd::cmd::send_status, std::uint32_t{f.card.info().rca} << 16,
                      sd::response_type::r1);
  f.host.submit(status);
  f.host.poll();
  const time::instant start = f.world.now();
  f.world.wait(start + driver::command_limit - time::microseconds(1));
  CHECK(f.host.poll()); // it asks to be called again
  CHECK(!status.done);
  f.world.wait(start + driver::command_limit);
  f.host.poll();
  CHECK(status.error() == io::error::io_failure);
  CHECK_EQ(f.host.stats().limits, 1u);
  CHECK_EQ(f.host.stats().resets, 1u);
  CHECK_EQ(f.dev.resets, resets + 1);
  f.dev.new_sticks = false;
  f.still_works(); // with the clock and the width it had
  CHECK_EQ(f.dev.divider(), 8u);
  CHECK(f.dev.four_bit());
}

TEST_CASE("sdhost: a block that a reset does not free fails each request at the limit") {
  fixture f;
  REQUIRE(f.up);
  f.dev.new_sticks = f.dev.new_survives_reset = true;
  const unsigned before = f.dev.commands;
  for (unsigned round = 1; round <= 3; ++round) {
    bare_request status(sd::cmd::send_status, 0, sd::response_type::r1);
    f.host.submit(status);
    REQUIRE(
        f.finish(status, driver::command_limit + driver::power_settle * 2 + time::milliseconds(1)));
    CHECK(status.error() == io::error::io_failure);
    CHECK_EQ(f.host.stats().resets, round);
  }
  CHECK_EQ(f.dev.commands, before + 1); // none is written over the one that hangs
}

TEST_CASE("sdhost: a state machine that stays busy fails the request before its command") {
  fixture f;
  REQUIRE(f.up);
  const unsigned before = f.dev.commands;
  f.dev.never_ready = true;
  bare_request status(sd::cmd::send_status, 0, sd::response_type::r1);
  f.host.submit(status);
  CHECK(!f.finish(status, driver::command_limit - time::milliseconds(1)));
  REQUIRE(f.finish(status, time::milliseconds(3)));
  CHECK(status.error() == io::error::io_failure);
  CHECK_EQ(f.dev.commands, before);
  f.dev.never_ready = false;
  f.still_works();
}

TEST_CASE("sdhost: a transfer that stops moving fails at wait_limit") {
  struct {
    bool writing;
    bool busy;
    io::error want;
  } const cases[] = {{false, false, io::error::io_failure}, // idle, with words missing
                     {true, false, io::error::io_failure},
                     {false, true, io::error::timed_out}, // its last block never settles
                     {true, true, io::error::timed_out}};
  for (const auto& c : cases) {
    fixture f;
    REQUIRE(f.up);
    if (c.busy)
      f.dev.settle_never_ends = true;
    else
      f.dev.stop_after_words = 100;
    std::array<std::byte, 512> mem{};
    bare_request r(c.writing ? sd::cmd::write_block : sd::cmd::read_single_block, 0,
                   sd::response_type::r1);
    r.data = c.writing ? sd::data_direction::write : sd::data_direction::read;
    r.blocks = 1;
    r.buffer = lease::borrow(std::span(mem));
    if (c.writing)
      r.buffer.append(512);
    f.host.submit(r);
    CHECK(!f.finish(r, driver::wait_limit - time::milliseconds(1)));
    REQUIRE(f.finish(r, time::milliseconds(3)));
    CHECK(r.error() == c.want);
    CHECK_EQ(f.host.stats().limits, 1u);
    CHECK_EQ(f.host.stats().resets, 1u);
    f.dev.settle_never_ends = false;
    f.dev.stop_after_words = -1;
  }
}

TEST_CASE("sdhost: an end of busy that never comes fails at wait_limit") {
  fixture f;
  REQUIRE(f.up);
  std::array<std::byte, 512> mem{};
  bare_request write(sd::cmd::write_multiple_block, 0, sd::response_type::r1);
  write.data = sd::data_direction::write;
  write.blocks = 1;
  write.buffer = lease::borrow(std::span(mem));
  write.buffer.append(512);
  f.host.submit(write);
  REQUIRE(f.finish(write));
  REQUIRE(write.status.has_value());
  f.dev.busy_never_ends = true;
  bare_request end(sd::cmd::stop_transmission, 0, sd::response_type::r1b);
  f.host.submit(end);
  CHECK(!f.finish(end, driver::wait_limit - time::milliseconds(1)));
  REQUIRE(f.finish(end, time::milliseconds(3)));
  CHECK(end.error() == io::error::timed_out);
  CHECK_EQ(f.host.stats().resets, 1u);
}

// The model reports no end of a busy that never began; it refuses a stop after a write
// without BUSYWAIT.
TEST_CASE("sdhost: CMD7, and CMD12 after a read, wait for no end of busy") {
  fixture f; // selects the card with CMD7
  REQUIRE(f.up);
  CHECK(f.write(8, 2, 0x5a).status.has_value()); // its stop does wait
  f.still_works();                               // a read of three blocks, and its stop
  CHECK(f.write(8, 2, 0xa5).status.has_value());
  CHECK(f.slot.stops >= 3);
  CHECK_EQ(f.host.stats().limits, 0u);
  CHECK_EQ(f.host.stats().resets, 0u);
}

// --- cancellation, refusals and the end ----------------------------------------------------------

TEST_CASE("sdhost: a read canceled in any phase leaves the block and the card usable") {
  for (int turns : {0, 1, 2, 3, 5, 40, 200}) {
    fixture f;
    REQUIRE(f.up);
    f.dev.command_steps = 3;
    f.fill(0, 8);
    std::array<std::byte, 8 * 512> mem{};
    io::cancel_source stop;
    bare_request r = read_of(mem, 8);
    r.token = stop.token();
    f.host.submit(r);
    for (int i = 0; i < turns; ++i) {
      f.host.poll();
      f.dev.step();
    }
    REQUIRE(!r.done);
    stop.request_cancel();
    f.host.poll();
    CHECK(r.error() == io::error::canceled);
    // The card driver's own way out: CMD12 stops the card.
    bare_request end(sd::cmd::stop_transmission, 0, sd::response_type::r1b);
    if (f.dev.commands > 0 && turns > 0) {
      f.host.submit(end);
      REQUIRE(f.finish(end));
      CHECK(end.status.has_value());
      f.still_works();
    }
    CHECK_EQ(f.host.stats().resets, 0u);
  }
}

TEST_CASE("sdhost: a write canceled in any phase leaves the block and the card usable") {
  struct hook_type : detached_hook {
    bool done = false;
  };
  for (const std::uint32_t blocks : {1u, 8u})
    for (int passes = 1; passes < 2000; ++passes) {
      fixture f;
      REQUIRE(f.up);
      f.dev.command_steps = 3;
      lease mem = f.buffer();
      std::memset(mem.append(blocks * 512).data(), 0x5a, blocks * 512);
      io::cancel_source stop;
      io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
      hook_type hook;
      hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_type*>(h)->done = true; };
      start_detached(f.settle(f.card.write_blocks(0, std::move(mem), stop.token()), out), &hook);
      const time::instant end = f.world.now() + time::seconds(5);
      for (int i = 0; i < passes && !hook.done; ++i)
        (void)f.pass(end);
      const bool late = hook.done;
      stop.request_cancel();
      while (!hook.done)
        REQUIRE(f.pass(end));
      CHECK_EQ(out.buffer.size(), blocks * 512u); // the caller's data comes back
      f.still_works();
      CHECK_EQ(f.host.stats().resets, 0u);
      if (late) { // canceled after its end: later passes only repeat this one
        CHECK(out.status.has_value());
        break;
      }
      CHECK(!out.status.has_value() || f.slot.block(blocks - 1)[511] == std::byte{0x5a});
    }
}

TEST_CASE("sdhost: a failed request leaves no block count in the block") {
  fixture f;
  REQUIRE(f.up);
  f.slot.data_crc_errors = 1;
  CHECK(f.read_error(10, 4) == io::error::io_failure);
  CHECK_EQ(f.dev.registers.peek(sregs::hblc), 0u);
}

TEST_CASE("sdhost: a request that does not fit its buffer or the block is refused unsent") {
  fixture f;
  REQUIRE(f.up);
  const unsigned before = f.dev.commands;
  std::array<std::byte, 4096> mem{};
  struct {
    std::uint32_t blocks, block_size;
  } const bad[] = {{0, 512}, {9, 512}, {512, 4}, {1, 0}, {1, 6}, {1, 2048}}; // only 9 overflow mem
  for (const auto& c : bad) {
    bare_request r = read_of(mem, c.blocks);
    r.block_size = c.block_size;
    f.host.submit(r);
    f.host.poll();
    CHECK(r.error() == io::error::invalid_argument);
  }
  bare_request w = read_of(mem, 1);
  w.data = sd::data_direction::write; // its lease is empty
  f.host.submit(w);
  f.host.poll();
  CHECK(w.error() == io::error::invalid_argument);
  CHECK_EQ(f.dev.commands, before);
}

TEST_CASE("sdhost: shutdown fails what runs and what waits with closed, and later requests") {
  fixture f;
  REQUIRE(f.up);
  bare_request a(sd::cmd::send_status, 0, sd::response_type::r1);
  bare_request b(sd::cmd::send_status, 0, sd::response_type::r1);
  bare_request c(sd::cmd::send_status, 0, sd::response_type::r1);
  f.host.submit(a);
  f.host.submit(b);
  f.host.poll();
  f.host.shutdown();
  CHECK(a.error() == io::error::closed);
  CHECK(b.error() == io::error::closed);
  CHECK(!f.dev.powered());
  f.host.submit(c);
  CHECK(!c.done);
  CHECK(f.host.poll());
  CHECK(c.error() == io::error::closed);
  CHECK(!f.host.poll());
}

TEST_CASE("sdhost: a program told of a stop may start the host and submit at once") {
  // Told by shutdown(), or by the poll() that refuses what came after one.
  for (const bool refused : {false, true}) {
    fixture f;
    REQUIRE(f.up);
    struct restarting : bare_request {
      explicit restarting(fixture& of)
          : bare_request(sd::cmd::send_status, 0, sd::response_type::r1), f(of) {
        on_complete = [](sd::request& r) noexcept {
          auto& self = static_cast<restarting&>(r);
          self.done = true;
          self.f.host.init(self.f.dev.bus(), time::clock_ref(self.f.clock), {.core_hz = core_hz});
          self.f.host.submit(self.next);
        };
      }
      fixture& f;
      bare_request next{sd::cmd::send_status, 0, sd::response_type::r1};
    } a(f);
    bare_request b(sd::cmd::send_status, 0, sd::response_type::r1);
    if (refused)
      f.host.shutdown();
    f.host.submit(a);
    f.host.submit(b);
    f.host.poll();
    if (!refused)
      f.host.shutdown();
    CHECK(a.error() == io::error::closed);
    CHECK(b.error() == io::error::closed);
    CHECK(!a.next.done); // the new start's
    CHECK(f.host.set_bus_width(1).has_value());
    f.host.shutdown();
    CHECK(a.next.error() == io::error::closed);
  }
}

TEST_CASE("sdhost: an interrupt with no request running is taken back") {
  fixture f;
  REQUIRE(f.up);
  f.dev.raise(sregs::sts_sdio);
  CHECK(f.dev.irq());
  CHECK(f.host.poll());
  CHECK(!f.dev.irq());
  CHECK_EQ(f.host.stats().stray_events, 1u);
}

TEST_CASE("sdhost: the FIFO's data flag, set with no request running, keeps no poll loop busy") {
  fixture f;
  REQUIRE(f.up);
  f.dev.raise(sregs::sts_data);
  CHECK(!f.host.poll());
  CHECK_EQ(f.host.stats().stray_events, 0u);
}

TEST_CASE("sdhost: a status left by an earlier request does not end the next") {
  fixture f;
  REQUIRE(f.up);
  f.dev.raise(sregs::sts_errors | sregs::sts_busy);
  f.still_works();
}

// --- the pins ----------------------------------------------------------------------------------

TEST_CASE("sdhost: the card's pins go to one of the two controllers, never to both") {
  using namespace bcm2835;
  bcm2835::testing::gpio_model gpio;
  gpio_bank bank(gpio.s.bus());
  const auto on = [&](gpio_function f) {
    unsigned pins = 0;
    for (unsigned pin = 48; pin <= 53; ++pin)
      pins += ((gpio.s.peek(gpio_regs::fsel + pin / 10 * 4) >> (pin % 10 * 3)) & 7) ==
              static_cast<std::uint64_t>(f);
    return pins;
  };
  REQUIRE(route(bank, pin_groups::card_sdhci).has_value());
  CHECK_EQ(on(gpio_function::alt3), 6u);
  REQUIRE(route(bank, pin_groups::card_sdhost).has_value());
  CHECK_EQ(on(gpio_function::alt0), 6u);
  CHECK_EQ(on(gpio_function::alt3), 0u);
}
