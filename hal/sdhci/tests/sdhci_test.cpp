// The SDHCI driver against its register model (sim_sdhci.hpp) with the simulated card
// behind it: initialization and its failures, the clock divider of version 2 and 3
// controllers, the card driver over the controller (identification, the R2 response's
// shift, the block contract for SDHC and SDSC cards), every error the controller reports
// (command timeout, CRC, data CRC, data timeout), card removal, cancellation, a Command
// Inhibit that never clears, and the interrupt line. Every fixture checks on destruction
// that the model saw no access the hardware would refuse (only 32-bit accesses), no
// controller rule broken and no card rule broken.
#include "sim_sdhci.hpp"

#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/testing/block_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sd/card.hpp>
#include <vtr/sd/high_speed.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

using sim_sdhci = sdhci::testing::sim_sdhci<>;
using model_bus = sim_sdhci::space::bus_type;
using driver = sdhci::host<model_bus>;
using card_t = sd::card<driver, exec::executor>;

constexpr std::uint32_t buf_size = 32768;
constexpr std::uint32_t buf_count = 8;
struct aligned_pool {
  alignas(4096) std::byte memory[buffer_pool::memory_required(buf_size, buf_count)];
  buffer_pool pool{memory, buf_size, buf_count};
};

// The card throws its failures (decision 0096): the helpers below return a thrown
// failure's code as the status, with an empty buffer, and record its kind here
// (thrown::none: nothing thrown).
using io::testing::thrown;
thrown last_thrown = thrown::none;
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

template <class Card>
struct basic_fixture {
  explicit basic_fixture(sd::testing::card_options co = {}, sim_sdhci::options mo = {},
                         sdhci::options o = {}, bool start = true)
      : sc(co), dev(sc, mo), card(drv, ex) {
    auto r = drv.init(dev.bus(), time::clock_ref(clock), o);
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
  }
  basic_fixture(const basic_fixture&) = delete;
  basic_fixture& operator=(const basic_fixture&) = delete;

  sd::testing::sim_card sc;
  sim_sdhci dev;
  driver drv;
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  Card card;
  aligned_pool buffers;
  bool ok = false, up = false;
  sdhci::init_error err{};

  using device_type = Card;
  Card& device() { return card; }
  lease buffer() { return buffers.pool.try_acquire(); }
  std::size_t buffers_free() { return buffers.pool.available(); }
  void lose_unflushed() {}
  void fail_device() { dev.remove_card(); } // every request: not_connected

  bool run(task<void> t, time::duration limit = time::seconds(60)) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    const time::instant end = world.now() + limit;
    for (int spins = 0; !hook.done; ++spins) {
      if (spins > 4'000'000)
        return false;
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      progress |= dev.step();
      progress |= drv.poll();
      if (progress)
        continue;
      const time::instant d = ex.next_timer();
      if (d == time::instant::max() || d > end)
        return false;
      world.wait(d);
    }
    return true;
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
    lease l = buffer();
    std::memset(l.append(n * 512).data(), v, n * 512);
    io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
    REQUIRE(run(write_into(card, lba, std::move(l), out)));
    return out;
  }
};

using fixture = basic_fixture<card_t>;
using high_speed_fixture = basic_fixture<sd::high_speed_card<driver, exec::executor>>;

template <class Fixture = fixture>
void contract_case(const char* name, sd::testing::card_options o = {}, sim_sdhci::options mo = {}) {
  Fixture f(o, mo);
  REQUIRE(f.up);
  const auto r = io::testing::run_block_case(f, name);
  if (!r.ok())
    std::fprintf(stderr, "  block contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                 r.expr);
  CHECK(r.ok());
}

} // namespace

// --- initialization ------------------------------------------------------------------------

TEST_CASE("sdhci: init resets the controller, powers the bus at 3.3 V and sets 400 kHz") {
  fixture f({}, {}, {}, false);
  REQUIRE(f.ok);
  CHECK(f.dev.resets >= 1u);
  CHECK_EQ(f.drv.base_clock(), 100'000'000u);
  const auto hc = f.dev.s.peek(sdhci::reg::host_control::offset);
  CHECK((hc & sdhci::bits::pc_power_on) != 0);
  CHECK((hc & (7u << 9)) == sdhci::bits::pc_volt_33);
  CHECK_EQ(f.dev.clock_divider(), 125u); // 100 MHz / (2 * 125) = 400 kHz
  CHECK(f.dev.s.peek(sdhci::reg::clock_control::offset) & sdhci::bits::cc_sd_enable);
  CHECK_EQ(f.dev.s.peek(sdhci::reg::interrupt_enable::offset), sdhci::bits::int_used);
  CHECK(f.drv.card_present());
}

TEST_CASE("sdhci: a reset that never finishes fails init") {
  sim_sdhci::options mo;
  mo.reset_sticks = true;
  fixture f({}, mo, {}, false);
  CHECK(!f.ok);
  CHECK(f.err == sdhci::init_error::reset_timeout);
}

TEST_CASE("sdhci: an internal clock that never stabilizes fails init") {
  sim_sdhci::options mo;
  mo.clock_never_stable = true;
  fixture f({}, mo, {}, false);
  CHECK(!f.ok);
  CHECK(f.err == sdhci::init_error::reset_timeout);
}

TEST_CASE("sdhci: no base clock in the capabilities and none given fails init") {
  sim_sdhci::options mo;
  mo.capabilities = 1u << 24;
  fixture f({}, mo, {}, false);
  CHECK(!f.ok);
  CHECK(f.err == sdhci::init_error::no_clock);
  sdhci::options o;
  o.base_clock_hz = 250'000'000; // the BCM2835's: from the tree
  fixture g({}, mo, o, false);
  CHECK(g.ok);
  CHECK_EQ(g.dev.clock_divider(), 313u); // 250 MHz / 626: 399.4 kHz, not above 400
}

TEST_CASE("sdhci: a version 2 controller divides by powers of two") {
  sim_sdhci::options mo;
  mo.version = 1; // 2.00
  mo.capabilities = (50u << 8) | (1u << 24);
  fixture f({}, mo, {}, false);
  REQUIRE(f.ok);
  CHECK_EQ(f.dev.clock_divider(), 64u); // 50 MHz / 128 = 390.6 kHz
  auto c = f.drv.set_clock(25'000'000);
  REQUIRE(c.has_value());
  CHECK_EQ(*c, 25'000'000u);
  CHECK_EQ(f.dev.clock_divider(), 1u);
}

// --- the card over the controller ---------------------------------------------------------

TEST_CASE("sdhci: an SDHC card initializes over the controller: 4-bit bus, 25 MHz") {
  fixture f;
  REQUIRE(f.up);
  CHECK(f.card.info().high_capacity);
  CHECK_EQ(f.card.info().blocks, 4096u);
  CHECK_EQ(f.card.info().clock_hz, 25'000'000u);
  CHECK_EQ(f.dev.clock_divider(), 2u);
  CHECK(f.dev.four_bit());
  // R2 shifted back to the register's numbering: the CID and CSD parse as the card built.
  const auto id = sd::parse_cid(f.card.info().cid);
  CHECK(std::string_view(id.product, 5) == "SDSIM");
  CHECK_EQ(id.serial, 0x12345678u);
}

TEST_CASE("sdhci: SDHC over the controller passes the block contract") {
  for (const char* name : io::testing::block_case_names)
    contract_case(name);
}

TEST_CASE("sdhci: SDSC over the controller passes the block contract") {
  sd::testing::card_options o;
  o.high_capacity = false;
  for (const char* name : io::testing::block_case_names)
    contract_case(name, o);
}

TEST_CASE("sdhci: multi-block reads and writes move every block through the buffer port") {
  fixture f;
  REQUIRE(f.up);
  auto w = f.write(200, 16, 0x42);
  REQUIRE(w.status.has_value());
  CHECK(f.sc.block(215)[511] == std::byte{0x42});
  for (int b = 0; b < 16; ++b)
    std::memset(f.sc.block(300 + b).data(), b, 512);
  auto r = f.read(300, 16);
  REQUIRE(r.status.has_value());
  for (int b = 0; b < 16; ++b)
    CHECK(r.buffer.bytes()[b * 512 + 100] == std::byte(b));
  CHECK(f.drv.stats().data_blocks >= 32u);
}

TEST_CASE("sdhci: a card is raised to high speed where the capabilities have it") {
  sim_sdhci::options mo;
  mo.capabilities |= sdhci::bits::cap_high_speed;
  high_speed_fixture f({}, mo);
  REQUIRE(f.up);
  CHECK(f.card.high_speed());
  CHECK(f.sc.high_speed());
  CHECK(f.dev.high_speed());
  CHECK_EQ(f.card.info().clock_hz, 50'000'000u);
  CHECK_EQ(f.dev.clock_hz(), 50'000'000u);
  CHECK(f.dev.four_bit()); // the other bits of the register stay
  // A card that comes back at default speed takes the controller back with it.
  f.dev.remove_card();
  CHECK(!f.read(1).status);
  f.dev.inserted = true;
  f.sc.o_.high_speed = false;
  f.sc.power_cycle();
  CHECK(f.read(1).status.has_value());
  CHECK(!f.dev.high_speed());
  CHECK_EQ(f.dev.clock_hz(), 25'000'000u);
}

TEST_CASE("sdhci: high speed over the controller passes the block contract") {
  sim_sdhci::options mo;
  mo.capabilities |= sdhci::bits::cap_high_speed;
  for (const char* name : io::testing::block_case_names)
    contract_case<high_speed_fixture>(name, {}, mo);
}

TEST_CASE("sdhci: a controller without high speed is left at default speed") {
  high_speed_fixture f;
  REQUIRE(f.up);
  CHECK(!f.card.high_speed());
  CHECK(!f.dev.high_speed());
  CHECK_EQ(f.dev.clock_hz(), 25'000'000u);
}

TEST_CASE("sdhci: a controller whose clock the caller gives is taken to have high speed") {
  sim_sdhci::options mo;
  mo.capabilities = 0; // the BCM2835's
  mo.base_clock_hz = 250'000'000;
  sdhci::options o;
  o.base_clock_hz = 250'000'000;
  high_speed_fixture f({}, mo, o);
  REQUIRE(f.up);
  CHECK(f.dev.high_speed());
  CHECK_EQ(f.card.info().clock_hz, 41'666'666u); // 250 MHz / 6
  CHECK_EQ(f.dev.clock_hz(), 41'666'666u);
}

TEST_CASE("sdhci: high speed is refused before init and after shutdown") {
  driver idle;
  CHECK(!idle.has_high_speed());
  CHECK(!idle.set_high_speed(true));
  fixture f;
  f.drv.shutdown();
  CHECK(!f.drv.set_high_speed(true));
}

// --- errors --------------------------------------------------------------------------------

TEST_CASE("sdhci: a command timeout is timed_out, and the CMD line is reset") {
  fixture f;
  REQUIRE(f.up);
  f.sc.no_answer.insert(sd::cmd::read_single_block);
  auto c = f.read(1);
  REQUIRE(!c.status.has_value());
  CHECK(c.status.error() == io::error::timed_out);
  CHECK(f.drv.stats().command_timeouts >= 1u);
  CHECK(f.drv.stats().line_resets >= 1u);
  f.sc.no_answer.clear();
  CHECK(f.read(1).status.has_value());
}

TEST_CASE("sdhci: a response CRC error is io_failure") {
  fixture f;
  REQUIRE(f.up);
  f.sc.response_crc_errors = 1;
  auto c = f.read(2);
  REQUIRE(!c.status.has_value());
  CHECK(c.status.error() == io::error::io_failure);
  CHECK_EQ(f.drv.stats().command_errors, 1u);
  CHECK(f.read(2).status.has_value());
}

TEST_CASE("sdhci: a data CRC error on a read is io_failure; the card is stopped and reused") {
  fixture f;
  REQUIRE(f.up);
  f.sc.data_crc_errors = 1;
  auto c = f.read(10, 4);
  REQUIRE(!c.status.has_value());
  CHECK(c.status.error() == io::error::io_failure);
  CHECK_EQ(f.drv.stats().data_errors, 1u);
  CHECK(f.sc.state() == sd::card_state::tran);
  CHECK(f.read(10, 4).status.has_value());
}

TEST_CASE("sdhci: a data CRC error on a write is io_failure") {
  fixture f;
  REQUIRE(f.up);
  f.sc.data_crc_errors = 1;
  auto c = f.write(20, 2, 7);
  REQUIRE(!c.status.has_value());
  CHECK(c.status.error() == io::error::io_failure);
  CHECK(f.write(20, 2, 8).status.has_value());
}

TEST_CASE("sdhci: a card that stops sending data is a data timeout: timed_out") {
  fixture f;
  REQUIRE(f.up);
  f.sc.data_stalls = 1; // the card takes the command and sends no data
  auto c = f.read(5, 2);
  REQUIRE(!c.status.has_value());
  CHECK(c.status.error() == io::error::timed_out);
  CHECK_EQ(f.drv.stats().data_timeouts, 1u);
  CHECK(f.sc.state() == sd::card_state::tran); // stopped with CMD12
  CHECK(f.read(5, 2).status.has_value());
}

TEST_CASE("sdhci: a removed card fails requests with not_connected") {
  fixture f;
  REQUIRE(f.up);
  f.dev.remove_card();
  auto c = f.read(1);
  REQUIRE(!c.status.has_value());
  CHECK(c.status.error() == io::error::not_connected);
  CHECK(last_thrown == thrown::io_failure);
  CHECK(!f.drv.card_present());
}

TEST_CASE("sdhci: with card detect broken the card is taken as present") {
  sdhci::options o;
  o.card_detect_broken = true;
  fixture f({}, {}, o, false);
  REQUIRE(f.ok);
  f.dev.inserted = false;
  CHECK(f.drv.card_present());
  auto r = f.init();
  REQUIRE(!r.has_value());
  CHECK(r.error() == io::error::timed_out); // nothing answers
}

TEST_CASE("sdhci: a canceled multi-block read resets the lines and leaves the card usable") {
  fixture f;
  REQUIRE(f.up);
  io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
  io::cancel_source src;
  struct body {
    static task<void> cancel_after(fixture& f, io::cancel_source& s) {
      for (int i = 0; i < 6; ++i)
        co_await f.ex.yield();
      s.request_cancel();
    }
    static task<void> run(fixture& f, io::cancel_source& s, io::completion<std::size_t>& o) {
      co_await when_all(fixture::read_into(f.card, 0, 64, f.buffer(), s.token(), o),
                        cancel_after(f, s));
    }
  };
  REQUIRE(f.run(body::run(f, src, out)));
  REQUIRE(!out.status.has_value());
  CHECK(out.status.error() == io::error::canceled);
  CHECK_EQ(f.drv.stats().cancels, 1u);
  CHECK(f.sc.state() == sd::card_state::tran);
  CHECK(f.read(3).status.has_value());
}

TEST_CASE("sdhci: a read canceled after blocks arrived gives the lease back as it went in") {
  fixture f;
  REQUIRE(f.up);
  io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
  io::cancel_source src;
  struct body {
    // Cancels once two blocks of the read have moved (bounded: a stalled read fails).
    static task<void> cancel_after_blocks(fixture& f, io::cancel_source& s) {
      const auto start = f.drv.stats().data_blocks;
      for (int i = 0; i < 100'000 && f.drv.stats().data_blocks < start + 2; ++i)
        co_await f.ex.yield();
      s.request_cancel();
    }
    static task<void> run(fixture& f, io::cancel_source& s, io::completion<std::size_t>& o) {
      co_await when_all(fixture::read_into(f.card, 0, 64, f.buffer(), s.token(), o),
                        cancel_after_blocks(f, s));
    }
  };
  REQUIRE(f.run(body::run(f, src, out)));
  REQUIRE(!out.status.has_value());
  CHECK(out.status.error() == io::error::canceled);
  CHECK(f.drv.stats().data_blocks >= 2u);
  CHECK(!out.buffer.empty());
  CHECK_EQ(out.buffer.size(), 0u); // the blocks that came before the cancel trimmed off
}

TEST_CASE("sdhci: a Command Inhibit that never clears fails init at the command limit") {
  sim_sdhci::options mo;
  mo.inhibit_sticks = true;
  fixture g({}, mo, {}, false);
  REQUIRE(g.ok);
  auto r = g.init();
  REQUIRE(!r.has_value());
  CHECK(r.error() == io::error::timed_out);
  CHECK_EQ(g.dev.commands, 0u); // nothing was written over the inhibit
}

TEST_CASE("sdhci: a Command Inhibit that never clears fails a request at inhibit_limit") {
  sim_sdhci::options mo;
  mo.inhibit_sticks = true;
  fixture g({}, mo, {}, false);
  REQUIRE(g.ok);
  struct waiter : sd::request {
    bool done = false;
  } w;
  w.cmd = {sd::cmd::go_idle_state, 0, sd::response_type::none};
  w.on_complete = [](sd::request& q) noexcept { static_cast<waiter&>(q).done = true; };
  g.drv.submit(w);
  // However often it is polled, the wait is timed (a busy loop polls fast; a card may
  // hold DAT0 busy for 500 ms).
  for (int i = 0; i < 300'000 && !w.done; ++i) {
    g.dev.step();
    g.drv.poll();
  }
  CHECK(!w.done);
  g.world.wait(g.world.now() + sdhci::inhibit_limit - time::milliseconds(1));
  g.drv.poll();
  CHECK(!w.done);
  g.world.wait(g.world.now() + time::milliseconds(1));
  g.drv.poll();
  REQUIRE(w.done);
  REQUIRE(!w.status.has_value());
  CHECK(w.status.error() == io::error::io_failure);
  CHECK_EQ(g.drv.stats().inhibit_timeouts, 1u);
  CHECK_EQ(g.dev.commands, 0u);
}

TEST_CASE("sdhci: the interrupt line rises with a completed command and falls when handled") {
  fixture f;
  REQUIRE(f.up);
  CHECK(!f.dev.irq());
  sd::request r;
  r.cmd = {sd::cmd::send_status, std::uint32_t{f.card.info().rca} << 16, sd::response_type::r1};
  bool done = false;
  r.context = &done;
  r.on_complete = [](sd::request& q) noexcept { *static_cast<bool*>(q.context) = true; };
  f.drv.submit(r);
  CHECK(!done); // never inline
  f.drv.poll(); // the command is written
  f.dev.step(); // and answered
  CHECK(f.dev.irq());
  f.drv.poll();
  CHECK(done);
  CHECK(r.status.has_value());
  CHECK(!f.dev.irq());
  CHECK(sd::state_of(r.response[0]) == sd::card_state::tran);
}

TEST_CASE("sdhci: shutdown fails queued requests with closed") {
  fixture f;
  REQUIRE(f.up);
  sd::request a, b;
  int closed = 0;
  for (auto* r : {&a, &b}) {
    r->cmd = {sd::cmd::send_status, std::uint32_t{f.card.info().rca} << 16, sd::response_type::r1};
    r->context = &closed;
    r->on_complete = [](sd::request& q) noexcept {
      if (!q.status && q.status.error() == io::error::closed)
        ++*static_cast<int*>(q.context);
    };
    f.drv.submit(*r);
  }
  f.drv.poll(); // a is written
  f.drv.shutdown();
  CHECK_EQ(closed, 2);
}

// --- review 2026-12-12-p13b-sd-lan95xx: P13BS-4, 8, 17 -------------------------------------

TEST_CASE("sdhci: a request after shutdown completes with closed, canceled or not") {
  fixture f;
  REQUIRE(f.up);
  f.drv.shutdown();
  sd::request a, b;
  int closed = 0;
  io::cancel_source src;
  for (auto* r : {&a, &b}) {
    r->cmd = {sd::cmd::send_status, std::uint32_t{f.card.info().rca} << 16, sd::response_type::r1};
    r->context = &closed;
    r->on_complete = [](sd::request& q) noexcept {
      if (!q.status && q.status.error() == io::error::closed)
        ++*static_cast<int*>(q.context);
    };
  }
  b.token = src.token();
  f.drv.submit(a);
  f.drv.submit(b);
  CHECK_EQ(closed, 0);  // never inline
  src.request_cancel(); // what sd::card's command_limit deadline does
  CHECK(f.drv.poll());
  CHECK_EQ(closed, 2);
  CHECK(!f.drv.poll());
}

TEST_CASE("sdhci: the card driver over a shut-down host fails at once, not at the limit") {
  fixture f;
  REQUIRE(f.up);
  f.drv.shutdown();
  const time::instant start = f.world.now();
  auto c = f.read(1);
  REQUIRE(!c.status.has_value());
  CHECK(c.status.error() == io::error::closed);
  CHECK(last_thrown == thrown::state_conflict);
  CHECK(f.world.now() == start);
  CHECK_EQ(f.buffers_free(), buf_count); // the lease went back to its pool
}

TEST_CASE("sdhci: stale completion status from before a command does not end it") {
  fixture f;
  REQUIRE(f.up);
  std::memset(f.sc.block(6).data(), 0x66, 512);
  // A late Command Complete and Transfer Complete (an earlier request's) pending when the
  // next read is written.
  f.dev.s.raise(sdhci::reg::interrupt_status::offset,
                sdhci::bits::int_cmd_complete | sdhci::bits::int_transfer_complete);
  auto c = f.read(6, 2);
  REQUIRE(c.status.has_value());
  CHECK(c.buffer.bytes()[0] == std::byte{0x66});
}

TEST_CASE("sdhci: a Transfer Complete before every block moved fails the request") {
  fixture f;
  REQUIRE(f.up);
  // A write, where only the controller can tell, through the card driver (which then
  // stops the card and waits out its programming).
  f.dev.end_transfer_after = 2;
  auto c = f.write(100, 4, 0x77);
  REQUIRE(!c.status.has_value());
  CHECK(c.status.error() == io::error::io_failure);
  CHECK(f.write(100, 4, 0x78).status.has_value());
  // A read straight at the controller (the card driver would also catch it by its length).
  std::array<std::byte, 4 * 512> mem{};
  struct waiter : sd::request {
    bool done = false;
  } w;
  w.cmd = {sd::cmd::read_multiple_block, 0, sd::response_type::r1};
  w.data = sd::data_direction::read;
  w.blocks = 4;
  w.buffer = lease::borrow(std::span(mem));
  w.on_complete = [](sd::request& q) noexcept { static_cast<waiter&>(q).done = true; };
  f.dev.end_transfer_after = 2;
  f.drv.submit(w);
  for (int i = 0; i < 10'000 && !w.done; ++i) {
    f.dev.step();
    f.drv.poll();
  }
  REQUIRE(w.done);
  REQUIRE(!w.status.has_value());
  CHECK(w.status.error() == io::error::io_failure);
}

TEST_CASE("sdhci: a canceled read resets the DAT line before the next command") {
  fixture f;
  REQUIRE(f.up);
  struct waiter : sd::request {
    bool done = false;
  } w;
  std::array<std::byte, 8 * 512> mem{};
  io::cancel_source src;
  w.cmd = {sd::cmd::read_multiple_block, 0, sd::response_type::r1};
  w.data = sd::data_direction::read;
  w.blocks = 8;
  w.buffer = lease::borrow(std::span(mem));
  w.token = src.token();
  w.on_complete = [](sd::request& q) noexcept { static_cast<waiter&>(q).done = true; };
  f.drv.submit(w);
  for (int i = 0; i < 4; ++i) { // the command and a block or two
    f.dev.step();
    f.drv.poll();
  }
  REQUIRE(!w.done);
  src.request_cancel();
  f.drv.poll();
  REQUIRE(w.done);
  CHECK(w.status.error() == io::error::canceled);
  // The controller's data transfer is over: no DAT inhibit left for the next command.
  CHECK(!f.dev.dat_busy());
  CHECK_EQ(f.drv.stats().line_resets, 1u);
  // CMD12 (R1b: it needs DAT) goes out at once; the card leaves its data state.
  sd::request stop;
  bool done = false;
  stop.cmd = {sd::cmd::stop_transmission, 0, sd::response_type::r1b};
  stop.context = &done;
  stop.on_complete = [](sd::request& q) noexcept { *static_cast<bool*>(q.context) = true; };
  f.drv.submit(stop);
  for (int i = 0; i < 8 && !done; ++i) {
    f.drv.poll();
    f.dev.step();
  }
  CHECK(done);
  CHECK(f.sc.state() == sd::card_state::tran);
}
