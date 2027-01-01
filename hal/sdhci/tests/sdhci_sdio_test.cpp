// The SDHCI driver with its SDIO option, under sdio::bus, against the register model
// (sim_sdhci.hpp) with the simulated SDIO card in its slot: a card started, blocks of every
// kind of size, a CMD53 the card refuses, commands and data that are disturbed, and the
// card's interrupt before, during and after a wait. What the bus itself does is tested in
// libraries/storage/sdio. Every fixture checks on destruction that no rule of the
// controller or of the card was broken.
#include <algorithm>
#include <cstdio>
#include <memory>
#include <optional>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/sdhci/testing/sim_sdhci.hpp>
#include <vtr/sdio/bus.hpp>
#include <vtr/sdio/testing/sim_io_card.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using sdio::testing::fifo_address;
using sdio::testing::wire;

namespace {

using model = sdhci::testing::sim_sdhci<sdio::testing::sim_io_card>;
using plain_bus = model::space::bus_type;
using driver = sdhci::host<sdhci::sdio_slot<plain_bus>>;
using reg_enable = sdhci::reg::interrupt_enable;
using reg_signal = sdhci::reg::signal_enable;

constexpr auto fixed = sdio::addressing::fixed;
constexpr std::byte canary{0x5a};

// How an operation ended: `code` where it threw, and what it gave.
struct result {
  bool finished = false, canceled = false;
  std::optional<io::error> code;
  std::uint8_t value = 0;
  bool good() const { return finished && !canceled && !code; }
};

struct fixture {
  explicit fixture(bool start = true) : dev(card), bus(ex, host) {
    REQUIRE(bring_up());
    if (start)
      REQUIRE(run(bus.start()).good());
  }
  ~fixture() {
    host.shutdown();
    for (const char* v : dev.violations)
      std::fprintf(stderr, "  a controller rule was broken: %s\n", v);
    for (const char* v : card.violations)
      std::fprintf(stderr, "  a card rule was broken: %s\n", v);
    CHECK(dev.violations.empty());
    CHECK(card.violations.empty());
    CHECK_EQ(dev.s.faults(), 0u);
  }
  fixture(const fixture&) = delete;
  fixture& operator=(const fixture&) = delete;

  sdio::testing::sim_io_card card;
  model dev;
  driver host;
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  sdio::bus<driver> bus;
  int steps_per_poll = 1; // what the controller does before the core looks

  bool bring_up() { return host.init(dev.bus(), time::clock_ref(clock)).has_value(); }
  bool enabled(std::uint32_t bit) const {
    return ((dev.s.peek(reg_enable::offset) | dev.s.peek(reg_signal::offset)) & bit) != 0;
  }

  template <class T>
  static task<void> settle(task<io::outcome<T>> op, result& out) {
    try {
      auto got = co_await std::move(op);
      out.canceled = !got;
      if constexpr (!std::is_void_v<T>) {
        if (got)
          out.value = *got;
      }
    } catch (const failure& e) {
      out.code = e.code();
    }
    out.finished = true;
  }
  static task<void> settle(task<io::completion<std::size_t>> op, result& out) {
    try {
      out.canceled = !(co_await std::move(op)).status;
    } catch (const failure& e) {
      out.code = e.code();
    }
    out.finished = true;
  }

  // Runs until `done`; false when nothing is left to do before `limit` from now.
  template <class Done>
  bool until(Done done, time::duration limit = time::seconds(30)) {
    const time::instant end = world.now() + limit;
    for (int spins = 0; !done(); ++spins) {
      REQUIRE(spins < 1'000'000);
      bool progress = exec::turn(ex);
      if (done())
        return true;
      for (int i = 0; i < steps_per_poll; ++i)
        progress |= dev.step();
      progress |= host.poll();
      if (progress || ex.has_ready() || done())
        continue;
      const time::instant next = std::min(ex.next_timer(), host.next_deadline());
      if (next == time::instant::max() || next > end)
        return false;
      world.wait(next);
    }
    return true;
  }
  // Lets everything run that needs no time.
  void settle_down() {
    (void)until([] { return false; }, time::duration{});
  }
  template <class Op>
  result run(Op op) {
    result out;
    start_detached(settle(std::move(op), out));
    REQUIRE(until([&] { return out.finished; }));
    return out;
  }

  auto radio() {
    auto two = bus.function(2);
    REQUIRE(run(two.enable({})).good());
    return two;
  }
};

// Memory of exactly `size` bytes, so that ASan sees an access past them, and four more that
// must stay as they were.
struct exact {
  explicit exact(std::uint32_t bytes) : size(bytes), memory(new std::byte[bytes + 4]) {
    std::fill_n(memory.get(), bytes + 4, canary);
  }
  std::uint32_t size;
  std::unique_ptr<std::byte[]> memory;
  lease borrow() { return lease::borrow(std::span(memory.get(), size + 4)); }
  bool whole() const {
    return std::all_of(memory.get() + size, memory.get() + size + 4,
                       [](std::byte b) { return b == canary; });
  }
};

constexpr std::uint32_t sizes[] = {1, 2, 3, 4, 5, 63, 64, 65, 510, 511, 512, 513, 1535, 2048};

} // namespace

static_assert(sdio::host_controller<driver>);
static_assert(sdhci::bits::sdio_transfer == sdio::cmd::io_rw_extended);
static_assert(sdhci::bits::sdio_failures == sdio::flag::failures);

TEST_CASE("only a host with an SDIO slot is an SDIO controller") {
  CHECK(sd::host_controller<sdhci::host<plain_bus>>);
  CHECK(!sdio::host_controller<sdhci::host<plain_bus>>);
  CHECK(sizeof(sdhci::host<plain_bus>) < sizeof(driver));
}

TEST_CASE("an SDIO card starts with four data lines at 25 MHz") {
  fixture f;
  CHECK_EQ(int{f.bus.info().bus_width}, 4);
  CHECK(f.dev.four_bit());
  CHECK_EQ(f.bus.info().clock_hz, 25'000'000u);
  CHECK_EQ(f.dev.clock_divider(), 2u);
}

TEST_CASE("a read of any size gives its bytes and leaves the next ones alone") {
  fixture f;
  auto two = f.radio();
  for (const std::uint32_t size : sizes) {
    exact to(size);
    std::vector<std::uint8_t> sent;
    for (std::uint32_t i = 0; i < size; ++i)
      sent.push_back(static_cast<std::uint8_t>(i * 7 + size));
    f.card.functions[2].fifo_out.assign(sent.begin(), sent.end());
    CHECK(f.run(two.read(fifo_address, fixed, size, to.borrow())).good());
    CHECK(std::memcmp(to.memory.get(), sent.data(), size) == 0);
    CHECK(to.whole());
    CHECK(f.card.functions[2].fifo_out.empty());
  }
}

TEST_CASE("a write of any size sends its bytes and no others") {
  fixture f;
  auto two = f.radio();
  for (const std::uint32_t size : sizes) {
    auto from = std::make_unique<std::byte[]>(size); // exact, so that ASan sees a longer read
    lease data = lease::borrow(std::span(from.get(), size));
    std::uint8_t next = 1;
    for (std::byte& b : data.append(size))
      b = std::byte{next++};
    f.card.functions[2].fifo_in.clear();
    CHECK(f.run(two.write(fifo_address, fixed, std::move(data))).good());
    const auto& got = f.card.functions[2].fifo_in;
    REQUIRE(got.size() == size);
    CHECK(std::memcmp(from.get(), got.data(), size) == 0);
  }
}

TEST_CASE("a transfer that the card refuses in R5 ends at its answer") {
  fixture f;
  auto two = f.radio();
  exact to(512);
  f.card.functions[2].refuse = sdio::flag::error;
  const time::instant before = f.world.now();
  CHECK(f.run(two.read(fifo_address, fixed, 512, to.borrow())).code == io::error::io_failure);
  CHECK(f.world.now() == before); // it waited for no data
  CHECK_EQ(f.bus.stats().failed_flags, 1u);
  CHECK(!f.dev.dat_busy());
  CHECK(f.run(two.read(fifo_address, fixed, 512, to.borrow())).good());
}

TEST_CASE("data that fails before the answer is looked at is told from a damaged answer") {
  fixture f;
  auto two = f.radio();
  exact to(512);
  f.steps_per_poll = 3;
  f.card.damage_block = 0;
  CHECK(f.run(two.read(fifo_address, fixed, 512, to.borrow())).code == io::error::io_failure);
  CHECK_EQ(f.bus.stats().data_errors, 1u);
  CHECK_EQ(f.bus.stats().damaged_answers, 0u);
  CHECK(f.run(two.read(fifo_address, fixed, 512, to.borrow())).good());
}

TEST_CASE("commands that are lost or damaged are asked about and the card stays usable") {
  for (const wire what :
       {wire::command_dropped, wire::command_damaged, wire::answer_dropped, wire::answer_damaged}) {
    fixture f;
    auto two = f.radio();
    exact to(512);
    f.card.on_wire(what, sdio::cmd::io_rw_extended);
    const result got = f.run(two.read(fifo_address, fixed, 512, to.borrow()));
    CHECK_EQ(got.good(), what == wire::command_damaged); // the card said that it was refused
    CHECK_EQ(f.bus.stats().questions, 1u);
    CHECK_EQ(f.bus.stats().damaged_answers, what == wire::answer_damaged ? 1u : 0u);
    CHECK(!f.bus.lost());
    CHECK(f.run(two.read(fifo_address, fixed, 512, to.borrow())).good());
  }
}

TEST_CASE("the card's interrupt ends a wait, and its flag is off before the waiter runs") {
  fixture f;
  auto two = f.radio();
  for (const bool before : {true, false}) {
    f.card.functions[2].cause = before;
    result got;
    start_detached(fixture::settle(f.bus.wait_interrupt(1u << 2), got));
    if (!before) {
      f.settle_down();
      CHECK(!got.finished);
      CHECK(f.enabled(sdhci::bits::int_card));
      CHECK(!f.dev.irq());
      f.card.functions[2].cause = true;
      CHECK(f.dev.irq());
    }
    REQUIRE(f.until([&] { return got.finished; }));
    CHECK_EQ(int{got.value}, 1 << 2);
    // The card still holds it, and the line is down.
    CHECK(f.card.interrupt());
    CHECK(!f.enabled(sdhci::bits::int_card));
    CHECK(!f.dev.irq());
    CHECK(f.run(two.write_byte(sdio::testing::cause_address, 1)).good());
  }
}

TEST_CASE("an interrupt raised while data moves is seen after it") {
  fixture f;
  auto two = f.radio();
  exact to(2048);
  result waited, moved;
  start_detached(fixture::settle(f.bus.wait_interrupt(1u << 2), waited));
  f.settle_down();
  start_detached(fixture::settle(two.read(fifo_address, fixed, 2048, to.borrow()), moved));
  REQUIRE(f.until([&] { return f.dev.dat_busy(); }));
  f.card.functions[2].cause = true;
  REQUIRE(f.until([&] { return moved.finished && waited.finished; }));
  CHECK(moved.good());
  CHECK_EQ(int{waited.value}, 1 << 2);
}

TEST_CASE("a canceled wait turns the card's flag off") {
  fixture f;
  (void)f.radio();
  io::cancel_source stop;
  result got;
  start_detached(fixture::settle(f.bus.wait_interrupt(1u << 2, stop.token()), got));
  f.settle_down();
  CHECK(f.enabled(sdhci::bits::int_card));
  stop.request_cancel();
  REQUIRE(f.until([&] { return got.finished; }));
  CHECK(got.canceled);
  CHECK(!f.enabled(sdhci::bits::int_card));
  f.card.functions[2].cause = true;
  CHECK(!f.dev.irq());
}

TEST_CASE("a shutdown, and an init, end the interrupt's wait") {
  for (const bool again : {false, true}) {
    fixture f;
    (void)f.radio();
    result got;
    start_detached(fixture::settle(f.bus.wait_interrupt(1u << 2), got));
    f.settle_down();
    CHECK(!got.finished);
    if (again) { // the waiter looks at the card, finds nothing, and waits on the new host
      REQUIRE(f.bring_up());
      CHECK(!f.enabled(sdhci::bits::int_card));
      REQUIRE(f.until([&] { return f.enabled(sdhci::bits::int_card); }));
      CHECK_EQ(f.bus.stats().idle_interrupts, 1u);
    }
    f.host.shutdown();
    REQUIRE(f.until([&] { return got.finished; }));
    CHECK(got.code == io::error::closed);
  }
}

TEST_CASE("a wait that begins on a host that is shut down ends") {
  fixture f(false);
  f.host.shutdown();
  bool called = false;
  f.host.arm_card_interrupt([](void* to) noexcept { *static_cast<bool*>(to) = true; }, &called);
  CHECK(!called); // never inside the call
  CHECK(f.host.poll());
  CHECK(called);
  called = false;
  CHECK(!f.host.poll());
  CHECK(!called); // once
}

TEST_CASE("a second shutdown ends a wait that began after the first") {
  fixture f(false);
  f.host.shutdown();
  int calls = 0;
  f.host.arm_card_interrupt([](void* to) noexcept { ++*static_cast<int*>(to); }, &calls);
  f.host.shutdown(); // the last word of a program that polls no more
  CHECK_EQ(calls, 1);
  f.host.shutdown();
  CHECK_EQ(calls, 1);
}
