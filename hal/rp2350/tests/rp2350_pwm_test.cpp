// The PWM slice for tasks (pwm.hpp) over its register model: decision 0088's contract on two
// slices, polled and by its interrupt; what the counter puts out; that no pulse is cut; the
// period that two outputs share; and the periods that the counter can make.
#include <array>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pwm/pwm.hpp>
#include <vtr/pwm/say.hpp>
#include <vtr/pwm/testing/contract.hpp>
#include <vtr/rp2350/pwm.hpp>
#include <vtr/rp2350/testing/pwm_model.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

using namespace vtr;
using pwm::error;
using pwm::polarity;
using pwm::waveform;
using model = rp2350::testing::pwm_model;
using slice = rp2350::pwm_slice<model::sp::bus_type>;
using result = pwm::result<waveform>;
static_assert(pwm::controller<slice>);
static_assert(pwm::channel<slice::channel>);

namespace {

constexpr std::uint32_t clock_hz = 150'000'000;

struct done_hook : detached_hook {
  bool done = false;
  done_hook() noexcept {
    on_done = [](detached_hook* hook) noexcept { static_cast<done_hook*>(hook)->done = true; };
  }
};

// Two slices of one block, each with its A output as a channel: independent ones, as the
// contract wants them.
struct bench {
  using controller_type = bench;
  using channel_type = slice::channel;

  explicit bench(bool by_interrupt = true) : interrupts(by_interrupt) {}
  bench(const bench&) = delete;

  model block;
  bool interrupts;
  std::uint64_t cycles = 0;
  slice first{block.registers.bus(), 0, clock_hz}, second{block.registers.bus(), 5, clock_hz};

  bench& controller() { return *this; }
  pwm::result<channel_type> attach(std::uint32_t n) noexcept {
    return n > 1 ? std::unexpected(error::invalid_argument) : (n == 0 ? first : second).attach(0);
  }
  bool poll() noexcept {
    const bool one = first.poll();
    return second.poll() || one;
  }
  void pass(std::uint64_t more) {
    block.advance(more);
    cycles += more;
  }
  // The loop: while nothing is to be done it sleeps until the interrupt, or looks every 10 us.
  bool until(const bool& done) {
    for (int round = 0; round < 100'000 && !done; ++round) {
      if (poll() || (interrupts && block.interrupt()))
        continue;
      const std::uint64_t sleep = interrupts ? block.until_interrupt() : 1'500;
      if (sleep == 0)
        return done; // it would sleep for ever
      pass(sleep);
    }
    return done;
  }
  bool run(vtr::task<void> work) {
    done_hook hook;
    start_detached(std::move(work), &hook);
    return until(hook.done);
  }
  time::instant now() const { return time::instant{static_cast<std::int64_t>(cycles * 20 / 3)}; }
  static unsigned slice_of(std::uint32_t n) { return n == 0 ? 0 : 5; }
  bool level(std::uint32_t n) { return block.level(slice_of(n), 0); }
  bool puts_out(std::uint32_t n, const waveform& wave) {
    return block.period(slice_of(n)) == pwm::to_ticks(wave.period_ns, clock_hz) &&
           block.high(slice_of(n), 0) == pwm::to_ticks(wave.duty_ns, clock_hz);
  }
  [[nodiscard]] unsigned faults() const {
    return block.registers.faults() + block.registers.alias_reads + block.unmodelled + block.cut;
  }
};

// One slice whose two outputs the program has.
struct pair {
  bench board;
  slice::channel one = *board.first.attach(0), two = *board.first.attach(1);

  result apply(slice::channel& to, waveform wave) {
    result out{std::unexpected(error::fault)};
    CHECK(board.run(set(to, wave, out)));
    return out;
  }
  static vtr::task<void> set(slice::channel& to, waveform wave, result& out) {
    out = co_await to.apply(wave);
  }
  static vtr::task<void> set_both(pair& of, waveform first, waveform second,
                                  std::array<result, 2>& out) {
    co_await vtr::when_all(set(of.one, first, out[0]), set(of.two, second, out[1]));
  }
  std::uint64_t period() { return board.block.period(0); }
  std::uint64_t high(unsigned out) { return board.block.high(0, out); }
};

constexpr waveform off{};
constexpr waveform inverted(waveform wave) {
  wave.polarity = polarity::inverted;
  return wave;
}

void check_contract(bool by_interrupt) {
  for (const char* name : pwm::testing::case_names) {
    bench board(by_interrupt);
    const auto seen = pwm::testing::run_case(board, name);
    if (!seen.ok())
      std::fprintf(stderr, "  pwm contract case %s, line %d: %s\n", seen.suite_case, seen.line,
                   seen.expr);
    CHECK(seen.ok());
    CHECK_EQ(board.faults(), 0u);
  }
}

} // namespace

TEST_CASE("pwm slice: the contract, woken by its interrupt") { check_contract(true); }
TEST_CASE("pwm slice: the contract, looked at now and then") { check_contract(false); }

TEST_CASE("pwm slice: the pins get the period and the duty that were asked for") {
  pair both;
  REQUIRE(both.apply(both.one, pwm::duty(25'000, 0.30)).has_value());
  CHECK_EQ(both.period(), 6'000u);
  CHECK_EQ(both.high(0), 1'800u);
  CHECK_EQ(both.high(1), 0u); // the other output stays low
  REQUIRE(both.apply(both.two, inverted(pwm::duty(25'000, 0.30))).has_value());
  CHECK_EQ(both.high(0), 1'800u);
  CHECK_EQ(both.high(1), 4'200u);
  REQUIRE(both.apply(both.one, pwm::duty(25'000, 0)).has_value());
  CHECK_EQ(both.high(0), 0u);
  REQUIRE(both.apply(both.one, pwm::duty(25'000, 1)).has_value());
  CHECK_EQ(both.high(0), 6'000u); // no gap in it
  CHECK_EQ(both.board.faults(), 0u);
}

TEST_CASE("pwm slice: a servo's slow period uses the divider") {
  pair both;
  const auto set =
      both.apply(both.one, pwm::pulse(time::milliseconds(20), time::microseconds(1500)));
  REQUIRE(set.has_value());
  // 3,000,000 cycles are 65,217.4 counts of 46: within half a count of what was asked.
  CHECK_EQ(both.period(), 65'217u * 46);
  CHECK_EQ(both.high(0), 4'891u * 46);
  CHECK_EQ(set->period_ns, 19'999'880u);
  CHECK_EQ(both.board.faults(), 0u);
}

TEST_CASE("pwm slice: a new duty begins with a period, and none is cut") {
  pair both;
  REQUIRE(both.apply(both.one, pwm::duty(1'000, 0.5)).has_value());
  both.board.pass(150'000 + 40'000); // in the middle of a pulse
  const std::uint64_t asked = both.board.cycles;
  REQUIRE(both.apply(both.one, pwm::duty(1'000, 0.1)).has_value());
  CHECK_EQ(both.board.cycles - asked, 110'000u); // the period that was running ended first
  CHECK_EQ(both.high(0), 15'000u);
  CHECK_EQ(both.board.faults(), 0u);
}

TEST_CASE("pwm slice: a new period or polarity goes through the inactive level") {
  pair both;
  REQUIRE(both.apply(both.one, pwm::duty(1'000, 0.5)).has_value());
  both.board.pass(10'000);
  std::uint64_t asked = both.board.cycles;
  REQUIRE(both.apply(both.one, pwm::duty(440, 0.5)).has_value());
  CHECK_EQ(both.board.cycles - asked, 140'000u);
  CHECK_EQ(both.period(), 340'908u); // 56,818 counts of 6 cycles, for 340,909.1
  both.board.pass(10'000);
  asked = both.board.cycles;
  REQUIRE(both.apply(both.one, inverted(pwm::duty(440, 0.25))).has_value());
  CHECK(both.board.cycles - asked >= 330'908u);
  CHECK(both.board.block.running(0));
  CHECK_EQ(both.board.faults(), 0u); // and nothing was cut
}

TEST_CASE("pwm slice: an output that is switched off has its inactive level, and the slice stops") {
  for (const bool turned : {false, true}) {
    pair both;
    const waveform on = turned ? inverted(pwm::duty(1'000, 0.5)) : pwm::duty(1'000, 0.5);
    REQUIRE(both.apply(both.one, on).has_value());
    REQUIRE(both.apply(both.two, on).has_value());
    waveform rest = on;
    rest.enabled = false;
    REQUIRE(both.apply(both.one, rest).has_value());
    CHECK(both.board.block.level(0, 0) == turned);
    CHECK(both.board.block.running(0)); // for the other one
    REQUIRE(both.apply(both.two, rest).has_value());
    CHECK(both.board.block.level(0, 1) == turned);
    CHECK(!both.board.block.running(0));
    CHECK_EQ(both.board.faults(), 0u);
  }
}

TEST_CASE("pwm slice: two outputs share a period, and the second cannot take another") {
  pair both;
  REQUIRE(both.apply(both.one, pwm::duty(1'000, 0)).has_value()); // enabled, at 0 %
  const auto refused = both.apply(both.two, pwm::duty(2'000, 0.5));
  REQUIRE(!refused);
  CHECK(refused.error() == error::unsupported);
  CHECK(!both.two.current().enabled);
  CHECK_EQ(both.period(), 150'000u);
  REQUIRE(both.apply(both.two, pwm::duty(1'000, 0.5)).has_value());
  const auto still = both.apply(both.two, pwm::duty(2'000, 0.5));
  REQUIRE(!still);
  CHECK_EQ(both.high(1), 75'000u); // it goes on as it did
  // Once the other is off, the period is its own.
  REQUIRE(both.apply(both.one, off).has_value());
  REQUIRE(both.apply(both.two, pwm::duty(2'000, 0.5)).has_value());
  CHECK_EQ(both.period(), 75'000u);
  CHECK_EQ(both.board.faults(), 0u);
}

TEST_CASE("pwm slice: both outputs change at one wrap") {
  pair both;
  REQUIRE(both.apply(both.one, pwm::duty(1'000, 0.5)).has_value());
  REQUIRE(both.apply(both.two, pwm::duty(1'000, 0.5)).has_value());
  both.board.pass(20'000);
  const std::uint64_t asked = both.board.cycles;
  CHECK_EQ(both.board.block.until_interrupt(), 0u); // nobody waits, so nothing wakes the program
  std::array<result, 2> out{std::unexpected(error::fault), std::unexpected(error::fault)};
  CHECK(both.board.run(pair::set_both(both, pwm::duty(1'000, 0.1), pwm::duty(1'000, 0.9), out)));
  CHECK(out[0].has_value() && out[1].has_value());
  CHECK(both.board.cycles - asked <= 150'000u);
  CHECK_EQ(both.high(0), 15'000u);
  CHECK_EQ(both.high(1), 135'000u);
  CHECK_EQ(both.board.block.registers.peek(rp2350::pwm_regs::irq0_inte), 0u);
  CHECK_EQ(both.board.faults(), 0u);
}

TEST_CASE("pwm slice: a task that applies again and again gets each period") {
  pair both;
  const auto twice = [](slice::channel& to) -> vtr::task<void> {
    co_await to.apply(pwm::duty(1'000, 0.2));
    co_await to.apply(pwm::duty(1'000, 0.4));
    co_await to.apply(pwm::duty(1'000, 0.6));
  };
  CHECK(both.board.run(twice(both.one)));
  CHECK_EQ(both.board.cycles, 300'000u);
  CHECK_EQ(both.high(0), 90'000u);
}

TEST_CASE("pwm slice: stop() leaves the pins inactive, and nothing wakes the program") {
  pair both;
  REQUIRE(both.apply(both.one, pwm::duty(1'000, 1)).has_value());
  result out{std::unexpected(error::fault)};
  done_hook hook;
  auto waits = pair::set(both.one, pwm::duty(1'000, 0.5), out);
  {
    bench& board = both.board;
    start_detached(std::move(waits), &hook);
    CHECK(!board.poll());
    CHECK(board.block.until_interrupt() != 0u);
    board.first.stop();
    CHECK(!board.block.running(0));
    CHECK(!board.block.level(0, 0));
    CHECK_EQ(board.block.until_interrupt(), 0u);
  }
  CHECK(!hook.done);
  // The waiting task's frame goes with the wrap that ends its wait. A wrap interrupts no more.
  both.board.block.registers.raise(rp2350::pwm_regs::intr, 1);
  CHECK(!both.board.block.interrupt());
  CHECK(both.board.until(hook.done));
}

TEST_CASE("pwm slice: stop() makes an inverted output low too, and touches nothing at rest") {
  pair both;
  both.board.first.stop();
  CHECK_EQ(both.board.block.registers.writes(), 0u);
  waveform on = inverted(pwm::duty(1'000, 0.5));
  REQUIRE(both.apply(both.two, on).has_value());
  on.enabled = false;
  REQUIRE(both.apply(both.two, on).has_value());
  CHECK(both.board.block.level(0, 1)); // its rest
  both.board.first.stop();
  CHECK(!both.board.block.level(0, 1));
}

TEST_CASE("pwm slice: a channel that was moved from refuses") {
  pair both;
  slice::channel taken = std::move(both.one);
  CHECK(both.one.quantize(pwm::duty(1'000, 0.5)).error() == error::invalid_argument);
  CHECK(!both.one.current().enabled);
  CHECK(taken.quantize(pwm::duty(1'000, 0.5)).has_value());
  const auto [died, said] = testing::panics_with([&] { (void)both.one.apply(off); });
  CHECK(died && said.find("moved from") != said.npos);
}

TEST_CASE("pwm slice: a period is within half a count of its divider, and gives itself again") {
  constexpr std::uint32_t most = rp2350::pwm_max_counts * rp2350::pwm_max_divider;
  unsigned bad = 0, seen = 0;
  const auto look = [&](std::uint32_t ticks) {
    const auto [divider, counts] = rp2350::pwm_period_of(ticks);
    const std::uint32_t made = divider * counts;
    const std::uint32_t away = made > ticks ? made - ticks : ticks - made;
    ++seen;
    bad += divider < 1 || divider > rp2350::pwm_max_divider || counts < rp2350::pwm_min_counts ||
           counts > rp2350::pwm_max_counts || away > divider / 2 + 1 ||
           rp2350::pwm_period_of(made) != rp2350::pwm_period{divider, counts};
  };
  for (std::uint32_t ticks = rp2350::pwm_min_counts; ticks <= most; ticks += 7)
    look(ticks);
  // Around the end of each divider's range.
  for (std::uint32_t divider = 1; divider < rp2350::pwm_max_divider; ++divider)
    for (std::uint32_t away = 0; away <= 2 * divider; ++away) {
      look(rp2350::pwm_max_counts * divider - away);
      look(rp2350::pwm_max_counts * divider + away);
    }
  look(most);
  CHECK(seen > 2'000'000u);
  CHECK_EQ(bad, 0u);
  CHECK((rp2350::pwm_period_of(65'536) == rp2350::pwm_period{2, 32'768}));
  CHECK((rp2350::pwm_period_of(65'535) == rp2350::pwm_period{1, 65'535}));
}

TEST_CASE("pwm slice: an output that idles high is high until an apply is in effect") {
  bench board;
  for (const unsigned n : {0u, 1u}) {
    CHECK(!board.block.level(0, n));
    auto out = board.first.attach(n, pwm::polarity::inverted);
    REQUIRE(out.has_value());
    CHECK(board.block.level(0, n));
    CHECK(!out->current().enabled);
    // Refused while the other output runs with another period: what comes back is the idle level.
    auto other = board.first.attach(1 - n);
    REQUIRE(other.has_value());
    const auto apply = [](auto& to, waveform wave, bool& good) -> vtr::task<void> {
      const auto got = co_await to.apply(wave);
      good = got.has_value();
    };
    bool good = false;
    REQUIRE(board.run(apply(*other, pwm::duty(1'000, 0.5), good)));
    CHECK(good);
    REQUIRE(board.run(apply(*out, pwm::duty(440, 0.5), good)));
    CHECK(!good);
    for (int round = 0; round < 3; ++round) {
      board.pass(500'000);
      (void)board.poll();
      CHECK_EQ(board.block.high(0, n), board.block.period(0));
    }
    REQUIRE(board.run(apply(*out, pwm::duty(1'000, 0), good)));
    CHECK(good);
    CHECK_EQ(board.block.high(0, n), 0u);
    REQUIRE(board.run(apply(*other, pwm::duty(1'000, 0), good))); // so that stop() cuts no pulse
    CHECK_EQ(board.faults(), 0u);
    board.first.stop();
    CHECK(!board.block.level(0, n) && !board.block.level(0, 1 - n));
  }
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pwm slice: the shortest and the longest period, and what lies past them") {
  bench board;
  auto out = board.attach(0);
  REQUIRE(out.has_value());
  CHECK(out->quantize(pwm::pulse(time::nanoseconds(27), {})).has_value()); // 4 cycles
  CHECK(out->quantize(pwm::pulse(time::nanoseconds(20), {})).error() == error::unsupported);
  CHECK(out->quantize(pwm::pulse(time::microseconds(111'409), {})).has_value());
  CHECK(out->quantize(pwm::pulse(time::microseconds(111'410), {})).error() == error::unsupported);
  CHECK_EQ(board.block.registers.writes(), 0u);
}

TEST_CASE("pwm slice: GPIO 0 to 31 have the slices and outputs of the datasheet's table") {
  constexpr std::array<std::array<unsigned, 3>, 6> some{
      {{0, 0, 0}, {15, 7, 1}, {16, 0, 0}, {17, 0, 1}, {25, 4, 1}, {29, 6, 1}}};
  for (const auto& [pin, number, output] : some) {
    CHECK_EQ(rp2350::pwm_slice_of(pin), number);
    CHECK_EQ(rp2350::pwm_output_of(pin), output);
  }
}
