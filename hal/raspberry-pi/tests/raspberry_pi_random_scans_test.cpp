// Random scans of random codes on a simulated Pi whose bus is harmed at random moments: split
// transactions late, unanswered or lost, packets sent twice or broken, endpoints halted, the
// scanner pulled out, and scanners whose data toggle never goes back. A number that nobody scanned
// must never be read, and the program must not ask again for every little thing.
#include "../examples/parcel_bench.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/raspberry_pi/usb_port.hpp>
#include <vtr/sim/search.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/any_scanner.hpp>

using vtr::time::milliseconds;
using vtr::time::seconds;

namespace {

using computer_type = decltype(parcel_bench::chip)::computer_type;
using vtr::usb::testing::keyboard_model;

constexpr std::uint8_t scanner_port = 3; // the bench has one of its own that types nothing
constexpr int scans_each = 12;

// How a run goes.
struct plan {
  double rate = 0;     // how likely each moment is harmed: a split's begin, and its end
  bool halts = false;  // the scanner's endpoint halts too
  bool pulls = false;  // and it is pulled out now and then
  bool sticks = false; // its data toggle never goes back
};

// Harms the bus now and then, once in each turn of the program's loop at most.
struct chaos {
  parcel_bench* on;
  keyboard_model* scanner;
  vtr::sim::rng* dice;
  plan how;
  bool begun = false, was_out = false;
  std::uint64_t harms = 0;

  bool poll() noexcept {
    auto& tt = on->chip.usb.tt;
    const bool out =
        std::ranges::any_of(tt.frames, [](const auto& one) { return !one.second.dropped; });
    if (begun && out != was_out && dice->chance(how.rate)) {
      ++harms;
      out ? harm_the_end() : harm_the_next();
    }
    was_out = out;
    return false;
  }
  [[nodiscard]] vtr::time::instant next_deadline() const noexcept {
    return vtr::time::instant::max();
  }

private:
  void harm_the_end() {
    if (dice->chance(0.5)) {
      on->chip.usb.tt.lose_completes = 1;
      return;
    }
    for (int microframe = 0; microframe < 8; ++microframe)
      on->chip.usb.step(); // and nobody serves the controller
  }
  void harm_the_next() {
    auto& usb = on->chip.usb;
    switch (dice->below(how.halts ? 6 : 5)) {
    case 0:
      usb.tt.lose_starts = 1;
      break;
    case 1:
      usb.miss_acks = 1;
      break;
    case 2:
      usb.xacterr_next = 1;
      break;
    case 3:
      usb.tt.lose_acks = 1;
      break;
    case 4:
      usb.tt.overrun_acks = 1;
      break;
    default:
      scanner->halted = true;
      break;
    }
  }
};

// What came of a run.
struct outcome {
  std::set<std::string> sent;
  std::vector<std::string> read;
  std::uint64_t asked = 0, harms = 0;
  bool bus_was_right = false;
};

// A scanner releases a key before the next one, or only where the same follows.
void type(keyboard_model& scanner, const std::string& digits, bool releases) {
  for (std::size_t at = 0; at < digits.size(); ++at) {
    scanner.press(0, {static_cast<std::uint8_t>(0x1e + digits[at] - '1')});
    if (releases || (at + 1 < digits.size() && digits[at + 1] == digits[at]))
      scanner.press(0, {});
  }
  scanner.press(0, {0x28});
  scanner.press(0, {});
}

vtr::task<void> scan_all(parcel_bench& on, computer_type& computer, chaos& harm, outcome& out) {
  auto& dice = *harm.dice;
  auto& scanner = *harm.scanner;
  co_await computer.time().sleep_for(seconds(3));
  harm.begun = true;
  for (int n = 0; n < scans_each; ++n) {
    std::string digits;
    for (int i = 0; i < 8; ++i)
      digits += i != 0 && dice.chance(0.5) ? digits.back() : static_cast<char>('1' + dice.below(9));
    out.sent.insert(digits);
    type(scanner, digits, dice.chance(0.5));
    if (dice.chance(0.25))
      scanner.press(0, {}); // a report that says nothing new: the other data PID
    constexpr std::array pauses{0, 100, 300, 900, 1100, 3000, 11'000};
    co_await computer.time().sleep_for(milliseconds(pauses[dice.below(pauses.size())]));
    if (harm.how.pulls && dice.chance(0.1)) {
      scanner.reports.clear();
      on.hub.unplug(scanner_port);
      co_await computer.time().sleep_for(milliseconds(500 + 100 * dice.below(15)));
      on.hub.plug(scanner_port, &scanner);
      co_await computer.time().sleep_for(seconds(2));
    }
  }
  co_await computer.time().sleep_for(seconds(2));
  harm.begun = false;
  co_await computer.time().sleep_for(seconds(12));
  on.stop.request_cancel();
}

vtr::task<void> read_all(parcel_bench& on, auto& from, outcome& out) {
  for (;;) {
    std::array<char, 64> room{};
    const auto line = co_await from.read_line(room, on.stop.token());
    if (!line)
      co_return;
    if (line->good())
      out.read.emplace_back(line->text());
    else
      ++out.asked;
  }
}

vtr::task<void> both(parcel_bench& on, computer_type& computer, auto& from, chaos& harm,
                     outcome& out) {
  co_await vtr::exec::when_all(
      vtr::io::cancel_token{}, [&](auto) { return read_all(on, from, out); },
      [&](auto) { return scan_all(on, computer, harm, out); });
  co_await from.close();
}

outcome run(vtr::sim::rng& dice, const plan& how) {
  parcel_bench on;
  keyboard_model scanner{dice.chance(0.5) ? vtr::usb::speed::low : vtr::usb::speed::full};
  on.chip.usb.keeps_toggles = how.sticks;
  on.hub.plug(scanner_port, &scanner);
  computer_type computer(on.chip);
  vtr::raspberry_pi::usb_port usb(computer);
  vtr::usb::any_scanner from(usb, computer.time());
  usb.start();
  from.start();
  outcome out;
  chaos harm{&on, &scanner, &dice, how};
  computer.run(both(on, computer, from, harm, out), harm);
  usb.shutdown();
  out.harms = harm.harms;
  out.bus_was_right = on.chip.usb.violations.empty();
  return out;
}

// Whatever is harmed: what is read was scanned.
void reads_only_what_was_scanned(vtr::sim::trial& trial) {
  auto& dice = trial.dice();
  constexpr std::array rates{0.0005, 0.002, 0.01, 0.04};
  const plan how{.rate = rates[dice.below(rates.size())],
                 .halts = dice.chance(0.4),
                 .pulls = dice.chance(0.6),
                 .sticks = dice.chance(0.3)};
  trial.note("rate {}, halts {}, pulls {}, sticks {}", how.rate, how.halts, how.pulls, how.sticks);
  const outcome out = run(dice, how);
  trial.note("{} harms: {} read, asked {} times", out.harms, out.read.size(), out.asked);
  trial.must(out.bus_was_right, "the driver keeps to the bus's rules");
  for (const std::string& number : out.read)
    trial.must(out.sent.contains(number), "{} was scanned", number);
}

} // namespace

TEST_CASE("pi scans: no number is read that nobody scanned, whatever happens on the bus") {
  CHECK(vtr::sim::search(60, reads_only_what_was_scanned));
}

TEST_CASE("pi scans: a bus that harms one split in 2,000 seldom asks for a scan again") {
  std::uint64_t asked = 0, harms = 0, read = 0;
  constexpr std::uint64_t runs = 40;
  for (std::uint64_t seed = 1; seed <= runs; ++seed) {
    vtr::sim::rng dice(seed);
    const outcome out = run(dice, {.rate = 0.0005});
    asked += out.asked;
    harms += out.harms;
    read += out.read.size();
    CHECK(out.bus_was_right);
  }
  CHECK(harms > runs * 4);  // else this has shown nothing
  CHECK(asked < harms / 4); // a driver that takes each failed read for a loss: two in five
  CHECK(read > runs * scans_each * 9 / 10);
}

TEST_CASE("pi scans: a bus that harms nothing never asks, and reads every scan") {
  for (std::uint64_t seed = 1; seed <= 4; ++seed) {
    vtr::sim::rng dice(seed);
    const outcome out = run(dice, {});
    CHECK_EQ(out.asked, 0u);
    CHECK_EQ(out.read.size(), std::size_t{scans_each});
  }
}
