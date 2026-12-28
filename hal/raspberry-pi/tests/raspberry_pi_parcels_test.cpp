// The parcel counter of the usage guide (examples/parcel_counter.hpp) over some minutes of a day on
// a simulated Pi, by what its screen shows: also while the firmware says nothing, and while the
// power supply is weak. One case for that: the program's objects are static, as on a Pi. The others
// run its tasks on objects of their own: what is on the screen when one split transaction of a scan
// comes late or is lost, for each of them in turn, and when the program cannot go on.
#include "../examples/parcel_bench.hpp"
#include "../examples/parcel_counter.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>

using vtr::time::seconds;

namespace {

// The screen at one moment.
struct look {
  std::string heat;
  std::array<unsigned, 3> paper;
  std::vector<std::string> parcels;
};

} // namespace

TEST_CASE("pi parcels: a firmware that is silent and comes back loses no parcel and shows no old "
          "heat") {
  static parcel_bench on;
  static std::vector<look> looks;
  const auto look_at = [](int second) {
    on.after(seconds(second), [] {
      look now{on.line(0), on.paper(0), {}};
      for (std::size_t row = 1; row < 22 && !on.line(row).empty(); ++row)
        now.parcels.push_back(on.line(row));
      looks.push_back(now);
    });
  };
  on.chip.firmware.temperature_mc = 47'000;
  constexpr int first = 6, parcels = 18, each = 5; // one every 5 seconds
  for (int n = 0; n < parcels; ++n)
    on.after(seconds(first + n * each), [n] { on.scan(std::to_string(1'000'000 + n)); });
  look_at(9);
  on.after(seconds(10), [] {
    on.chip.mailbox.late = true;
    on.chip.firmware.temperature_mc = 60'000;
  });
  look_at(20);
  look_at(50);
  std::size_t before = 0, asked = 0; // the questions that the silent firmware got
  on.after(seconds(20), [&] { before = on.chip.mailbox.held.size(); });
  on.after(seconds(50), [&] { asked = on.chip.mailbox.held.size() - before; });
  on.after(seconds(51), [] { on.chip.mailbox.late = false; });
  look_at(62);
  on.after(seconds(63), [] { on.chip.firmware.throttle_now = 1; });
  look_at(70);
  on.after(seconds(71), [] { on.chip.firmware.throttle_now = 0; });
  look_at(80);
  on.after(seconds(100), [] { on.stop.request_cancel(); });
  look_at(99);

  static decltype(on.chip)::computer_type computer(on.chip);
  parcel_counter(computer, on.stop.token());

  REQUIRE(looks.size() == 7u);
  CHECK_EQ(looks[0].heat, "47 \xc2\xb0"
                          "C");
  CHECK(looks[0].paper[2] > looks[0].paper[0]); // blue
  for (const std::size_t silent : {1u, 2u})
    CHECK_EQ(looks[silent].heat, "The heat is not known.");
  CHECK(asked >= 4u);  // it is asked again,
  CHECK(asked <= 10u); // and no more than twice in 7 seconds
  CHECK_EQ(looks[3].heat, "60 \xc2\xb0"
                          "C");
  CHECK(looks[4].paper[0] > looks[4].paper[2]); // red
  CHECK(looks[5].paper[2] > looks[5].paper[0]);
  CHECK_EQ(looks[2].parcels.size(), 9u); // those of 6 to 46 seconds
  REQUIRE(looks[6].parcels.size() == static_cast<std::size_t>(parcels));
  for (int n = 0; n < parcels; ++n)
    CHECK_EQ(looks[6].parcels[static_cast<std::size_t>(n)],
             std::to_string(n + 1) + "  " + std::to_string(1'000'000 + n));
}

namespace {

using computer_type = decltype(parcel_bench::chip)::computer_type;
using vtr::usb::testing::keyboard_model;

void type(keyboard_model& on, std::string_view digits) {
  for (const char digit : digits)
    on.type(static_cast<std::uint8_t>(0x1e + (digit - '1')));
  on.type(0x28);
}

enum class fault : std::uint8_t { late, unanswered };

// Something else in the program's loop that harms one split transaction, the `nth` while somebody
// scans: it takes a millisecond, or the answer to a complete split is lost on the wire.
struct harm {
  parcel_bench* on;
  fault what;
  int nth;
  keyboard_model* other = nullptr;
  bool resting = false; // it is to harm one while nobody scans
  bool scanning = false, was_out = false, done = false;

  bool poll() noexcept {
    const bool out = !on->chip.usb.tt.frames.empty();
    const bool counts = (scanning || resting) && out && !was_out;
    if (!out) // the hub takes a report as the split begins
      scanning = !on->scanner.reports.empty() || (other != nullptr && !other->reports.empty());
    if (counts && !done && nth-- == 0) {
      done = true;
      if (what == fault::unanswered)
        on->chip.usb.tt.lose_completes = 1;
      for (int microframe = 0; microframe < 8 && what == fault::late; ++microframe)
        on->chip.usb.step(); // and nobody serves the controller
    }
    was_out = out;
    return false;
  }
  [[nodiscard]] vtr::time::instant next_deadline() const noexcept {
    return vtr::time::instant::max();
  }
};

constexpr std::string_view first_code = "1234567", next_code = "7654321", other_code = "2222222";
constexpr std::string_view again = "Please scan that again: a part of it was lost";

vtr::task<void> scans(parcel_bench& on, computer_type& computer, keyboard_model* other) {
  co_await computer.time().sleep_for(seconds(3));
  type(on.scanner, first_code);
  if (other != nullptr)
    type(*other, other_code);
  co_await computer.time().sleep_for(seconds(2));
  type(on.scanner, next_code);
  co_await computer.time().sleep_for(seconds(2));
  on.stop.request_cancel();
}

vtr::task<void> shop(parcel_bench& on, computer_type& computer, auto& scanner, text::grid& page,
                     keyboard_model* other) {
  co_await vtr::exec::when_all(
      vtr::io::cancel_token{}, [&](auto) { return count_parcels(scanner, page, on.stop.token()); },
      [&](auto) { return scans(on, computer, other); });
  co_await scanner.close();
}

// What the screen shows after two scans with one scanner, and one with `two`, with that harm.
std::vector<std::string> harmed(bool two, harm& it, parcel_bench& on) {
  keyboard_model other{vtr::usb::speed::low};
  if (two) {
    on.hub.plug(3, &other);
    it.other = &other;
  }
  computer_type computer(on.chip);
  pi::text_screen<640, 360> screen(computer);
  pi::usb_port usb(computer);
  vtr::usb::any_scanner scanner(usb, computer.time());
  screen.start();
  usb.start();
  scanner.start();
  computer.run(shop(on, computer, scanner, screen.page(), it.other), it);
  usb.shutdown();
  std::vector<std::string> lines;
  for (std::size_t row = 1; row < 22 && !on.line(row).empty(); ++row)
    lines.push_back(on.line(row));
  return lines;
}

// Harms each split transaction of the scans in turn. Every scan is on the screen as it was, or the
// person was asked to scan again; nothing else is.
void harm_each(bool two, fault what) {
  int told = 0, nth = 0;
  for (;; ++nth) {
    parcel_bench on;
    harm it{&on, what, nth};
    const std::vector<std::string> lines = harmed(two, it, on);
    if (!it.done)
      break;
    int good = 0, asked = 0;
    bool right = true;
    std::vector<std::string_view> left{first_code, next_code};
    if (two)
      left.push_back(other_code);
    const std::size_t scans = left.size();
    for (const std::string& line : lines) {
      if (line == again) {
        ++asked;
        continue;
      }
      const std::string number = std::to_string(++good) + "  ";
      const auto code = std::ranges::find_if(
          left, [&](std::string_view each) { return line == number + std::string(each); });
      right = right && code != left.end();
      if (code != left.end())
        left.erase(code);
    }
    right = right && static_cast<std::size_t>(good + asked) >= scans && asked <= 2;
    CHECK(right);
    if (!right) {
      std::fprintf(stderr, "  split %d:\n", nth);
      for (const std::string& line : lines)
        std::fprintf(stderr, "    | %s\n", line.c_str());
    }
    told += asked != 0;
  }
  CHECK(nth >= (two ? 48 : 32)); // a report for each key and each release, of each scan
  CHECK(told >= nth / 2);        // else this has harmed nothing
}

// A scanner of which nothing can be read any more.
struct broken_scanner {
  bool closed = false;
  vtr::task<std::optional<vtr::usb::scanned_line>> read_line(std::span<char>,
                                                             vtr::io::cancel_token) {
    vtr::raise<vtr::state_conflict>(vtr::errc::closed);
    co_return std::nullopt;
  }
  vtr::task<void> close() {
    closed = true;
    co_return;
  }
};

} // namespace

TEST_CASE("pi parcels: a split that comes late costs a scan at most, and that is said") {
  harm_each(false, fault::late);
}

TEST_CASE("pi parcels: a split without an answer costs a scan at most, and that is said") {
  harm_each(false, fault::unanswered);
}

TEST_CASE("pi parcels: the same with two scanners that type at once") {
  harm_each(true, fault::late);
  harm_each(true, fault::unanswered);
}

TEST_CASE("pi parcels: a good scan that is asked for again counts once") {
  for (const fault what : {fault::late, fault::unanswered}) {
    parcel_bench on;
    harm it{&on, what, 0};
    it.done = true;
    on.after(seconds(4), [&] {
      CHECK(on.scanner.reports.empty());
      it.resting = true;
      it.done = false;
    });
    on.after(seconds(6), [&] { type(on.scanner, next_code); }); // as the screen asks
    const std::vector<std::string> lines = harmed(false, it, on);
    CHECK(it.done);
    CHECK(lines == std::vector<std::string>{"1  1234567", std::string(again), "2  7654321"});
  }
}

TEST_CASE("pi parcels: why the program cannot go on stays on the screen") {
  parcel_bench on;
  computer_type computer(on.chip);
  pi::text_screen<640, 360> screen(computer);
  screen.start();
  broken_scanner scanner;
  computer.run(work(computer, scanner, screen.page(), {}));
  CHECK(scanner.closed);
  CHECK_EQ(on.line(0), std::string(vtr::state_conflict(vtr::errc::closed).what()));
  CHECK(on.paper(0)[0] > on.paper(0)[2]); // red
}
