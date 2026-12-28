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

using vtr::time::milliseconds;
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

enum class fault : std::uint8_t { late, unanswered, never_asked, repeated };

// Something that harms one split transaction, the `nth` while somebody scans: the program's loop
// takes a millisecond, the answer to a complete split or the start split is lost on the wire, or
// the scanner does not hear that its report was taken, and sends it once more.
struct harm {
  parcel_bench* on;
  fault what;
  int nth;
  keyboard_model* other = nullptr;
  vtr::time::duration gap = seconds(2); // between the two scans
  bool resting = false;                 // it is to harm one while nobody scans
  bool every = false;                   // and all that come after it
  int second = 0;                       // and the one that comes so many after it, if any
  bool armed = false;                   // that one is still to come
  bool scanning = false, was_out = false, done = false;

  bool poll() noexcept {
    auto& tt = on->chip.usb.tt;
    const bool out =
        std::ranges::any_of(tt.frames, [](const auto& one) { return !one.second.dropped; });
    if (!out) // the hub takes a report as the split begins
      scanning = !on->scanner.reports.empty() || (other != nullptr && !other->reports.empty());
    const bool before = what == fault::never_asked || what == fault::repeated; // it begins
    const bool counts = (scanning || resting) && was_out == before && out != before;
    if (counts && (done && !armed ? every : nth-- == 0)) {
      done = true;
      armed = second != 0;
      nth = second - 1;
      second = 0;
      if (what == fault::unanswered)
        tt.lose_completes = 1;
      if (what == fault::never_asked)
        tt.lose_starts = 1;
      if (what == fault::repeated)
        on->chip.usb.miss_acks = 1;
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
constexpr std::string_view again = "Please scan the last parcels again: ";

std::vector<std::string> list_of(const parcel_bench& on) {
  std::vector<std::string> lines;
  for (std::size_t row = 1; row < 22 && !on.line(row).empty(); ++row)
    lines.push_back(on.line(row));
  return lines;
}

// The list after the scans, and after the person did what it says.
struct lists {
  std::vector<std::string> before, after;
};

vtr::task<void> scans(parcel_bench& on, computer_type& computer, harm& it, lists& out) {
  co_await computer.time().sleep_for(seconds(3));
  type(on.scanner, first_code);
  if (it.other != nullptr)
    type(*it.other, other_code);
  co_await computer.time().sleep_for(it.gap);
  type(on.scanner, next_code);
  co_await computer.time().sleep_for(seconds(2));
  out.before = list_of(on);
  // Again and again, as long as it asks: also the parcels that it has.
  std::size_t asked = 0;
  for (const std::string& line : out.before)
    asked += line.starts_with(again);
  for (int round = 0; round < 4 && asked != 0; ++round) {
    for (const std::string_view code : {first_code, next_code, other_code}) {
      if (code != other_code)
        type(on.scanner, code);
      else if (it.other != nullptr)
        type(*it.other, code);
      co_await computer.time().sleep_for(milliseconds(700));
    }
    co_await computer.time().sleep_for(seconds(2));
    std::size_t now = 0;
    for (const std::string& line : list_of(on))
      now += line.starts_with(again);
    if (now == asked)
      break;
    asked = now;
  }
  out.after = list_of(on);
  on.stop.request_cancel();
}

vtr::task<void> shop(parcel_bench& on, computer_type& computer, auto& scanner, text::grid& page,
                     harm& it, lists& out) {
  parcel_list list;
  co_await vtr::exec::when_all(
      vtr::io::cancel_token{},
      [&](auto) { return count_parcels(scanner, page, list, on.stop.token()); },
      [&](auto) { return scans(on, computer, it, out); });
  co_await scanner.close();
}

// What the list shows with two scans of one scanner, and one of another with `two`, with that harm.
lists harmed(bool two, harm& it, parcel_bench& on) {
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
  lists out;
  computer.run(shop(on, computer, scanner, screen.page(), it, out), it);
  usb.shutdown();
  return out;
}

// What a list says: whether each parcel on it was scanned and has the next number, once; how many
// it lacks, and how often it asks for the last ones.
struct reading {
  bool right = true;
  std::size_t missing = 0, asked = 0;
};
reading read(const std::vector<std::string>& lines, bool two) {
  reading out;
  int count = 0;
  std::vector<std::string_view> left{first_code, next_code}, on_it;
  if (two)
    left.push_back(other_code);
  for (const std::string& line : lines) {
    if (line.starts_with(again)) {
      ++out.asked;
      continue;
    }
    if (std::ranges::any_of(on_it, [&](std::string_view each) {
          return line == std::string(each) + " is on the list already";
        }))
      continue;
    const std::string number = std::to_string(++count) + "  ";
    const auto code = std::ranges::find_if(
        left, [&](std::string_view each) { return line == number + std::string(each); });
    if (code == left.end()) {
      out.right = false;
    } else {
      on_it.push_back(*code);
      left.erase(code);
    }
  }
  out.missing = left.size();
  return out;
}

// Harms each split transaction of the scans in turn. Every scan is on the list as it was, or the
// person is asked for the last ones again, and only then; who does that has every parcel on it,
// once. A scanner that was not asked, or sends a report twice, loses none.
// With `second`, the split so many after it is harmed too: then nobody can tell none from two that
// were lost, and a person may be asked in vain.
void harm_each(bool two, fault what, vtr::time::duration gap, int second = 0) {
  int told = 0, nth = 0;
  for (;; ++nth) {
    parcel_bench on;
    harm it{&on, what, nth};
    it.gap = gap;
    it.second = second;
    const lists lines = harmed(two, it, on);
    if (!it.done || it.armed)
      break;
    CHECK_EQ(on.chip.usb.tt.lose_starts + on.chip.usb.tt.lose_completes, 0u);
    if (what == fault::never_asked || what == fault::repeated)
      CHECK_EQ(on.chip.usb.repeats, what == fault::repeated ? 1u : 0u);
    const reading before = read(lines.before, two), after = read(lines.after, two);
    const bool right = before.right && (before.missing == 0 || before.asked != 0) &&
                       (before.missing != 0 || before.asked == 0 || second != 0) &&
                       before.asked <= 2 && after.right && after.missing == 0;
    CHECK(right);
    if (!right) {
      std::fprintf(stderr, "  split %d, %lld ms:\n", nth,
                   static_cast<long long>(gap.ns / 1'000'000));
      for (const auto* list : {&lines.before, &lines.after})
        for (const std::string& line : *list)
          std::fprintf(stderr, "    %c %s\n", list == &lines.before ? '|' : '>', line.c_str());
    }
    told += before.asked != 0;
  }
  // A report for each key and each release, of each scan; the first of a scan is not among those
  // that are harmed before they begin.
  CHECK(nth >= (two ? 48 : 30) - second);
  if (what == fault::late || what == fault::unanswered)
    CHECK(told >= nth / 2); // else this has harmed nothing
  else // the first of all may be: nobody knows yet whether the scanner began where the driver did
    CHECK(told <= (what == fault::never_asked ? 1 : 0));
}

// One parcel after the other, each scanned until it is on the list: again only when the screen
// asks. How often each was scanned, and how often it asked.
struct effort {
  std::array<int, 3> scans{};
  std::size_t asked = 0;
  std::vector<std::string> list;
};
vtr::task<void> careful(parcel_bench& on, computer_type& computer, effort& out) {
  constexpr std::array<std::string_view, 3> codes{first_code, next_code, other_code};
  co_await computer.time().sleep_for(seconds(3));
  for (std::size_t n = 0; n < codes.size(); ++n)
    for (bool again_please = true; again_please && out.scans[n] < 5;) {
      type(on.scanner, codes[n]);
      ++out.scans[n];
      co_await computer.time().sleep_for(milliseconds(2500)); // they look at the screen
      const std::size_t asked = read(list_of(on), true).asked;
      again_please = asked != out.asked;
      out.asked = asked;
    }
  out.list = list_of(on);
  on.stop.request_cancel();
}

effort with_care(parcel_bench& on, harm& it) {
  computer_type computer(on.chip);
  pi::text_screen<640, 360> screen(computer);
  pi::usb_port usb(computer);
  vtr::usb::any_scanner scanner(usb, computer.time());
  screen.start();
  usb.start();
  scanner.start();
  effort out;
  parcel_list list;
  computer.run(
      [](auto& bench, auto& pi, auto& from, text::grid& page, parcel_list& parcels,
         effort& took) -> vtr::task<void> {
        co_await vtr::exec::when_all(
            vtr::io::cancel_token{},
            [&](auto) { return count_parcels(from, page, parcels, bench.stop.token()); },
            [&](auto) { return careful(bench, pi, took); });
        co_await from.close();
      }(on, computer, scanner, screen.page(), list, out),
      it);
  usb.shutdown();
  return out;
}

// Between two parcels: at once, before a lost Enter is told, just after that, and later.
constexpr vtr::time::duration gaps[] = {milliseconds(300), milliseconds(700), milliseconds(1100),
                                        seconds(3)};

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
  for (const auto gap : gaps)
    harm_each(false, fault::late, gap);
}

TEST_CASE("pi parcels: a split without an answer costs a scan at most, and that is said") {
  for (const auto gap : gaps)
    harm_each(false, fault::unanswered, gap);
}

TEST_CASE("pi parcels: the same with two scanners that type at once") {
  harm_each(true, fault::late, milliseconds(700));
  harm_each(true, fault::unanswered, seconds(2));
}

TEST_CASE("pi parcels: whoever is asked once scans once more, whichever split was lost") {
  for (const fault what : {fault::late, fault::unanswered}) {
    int again_once = 0, nth = 0;
    for (;; ++nth) {
      parcel_bench on;
      harm it{&on, what, nth};
      const effort took = with_care(on, it);
      if (!it.done)
        break;
      const int scans = took.scans[0] + took.scans[1] + took.scans[2];
      if (scans > 4 || took.asked > 1)
        std::fprintf(stderr, "  split %d: %d scans, asked %zu times\n", nth, scans, took.asked);
      CHECK(scans <= 4); // of three parcels
      CHECK_EQ(took.asked, static_cast<std::size_t>(scans - 3));
      const reading at_the_end = read(took.list, true);
      CHECK(at_the_end.right);
      CHECK_EQ(at_the_end.missing, 0u);
      again_once += scans == 4;
    }
    CHECK(nth >= 48);
    CHECK(again_once >= nth / 2); // else this has harmed nothing
  }
}

TEST_CASE("pi parcels: two splits that come late, one soon after the other, hide no scan") {
  for (const int second : {1, 2, 3})
    harm_each(false, fault::late, milliseconds(300), second);
  harm_each(true, fault::late, milliseconds(300), 2); // of one scanner, or of both
}

TEST_CASE("pi parcels: a report that is sent twice, or asked for in vain, costs nothing") {
  for (const fault what : {fault::never_asked, fault::repeated}) {
    harm_each(false, what, milliseconds(300));
    harm_each(true, what, milliseconds(700));
  }
}

TEST_CASE("pi parcels: a read that fails while nobody scans costs nothing") {
  for (const fault what : {fault::late, fault::unanswered, fault::never_asked}) {
    parcel_bench on;
    harm it{&on, what, 0};
    it.done = true;
    on.after(seconds(4), [&] {
      CHECK(on.scanner.reports.empty());
      it.resting = true;
      it.done = false;
    });
    const lists lines = harmed(false, it, on);
    CHECK(it.done);
    CHECK(lines.before == std::vector<std::string>{"1  1234567", "2  7654321"});
  }
}

TEST_CASE("pi parcels: a parcel that was counted before the scanner failed counts once") {
  parcel_bench on;
  harm it{&on, fault::unanswered, 0};
  it.gap = seconds(3);
  it.done = true;
  on.after(seconds(4), [&] { on.chip.usb.tt.lose_completes = 3; }); // the first one is on the list
  const lists lines = harmed(false, it, on);
  REQUIRE(lines.before.size() == 3u);
  CHECK_EQ(lines.before[0], "1  1234567");
  CHECK_EQ(lines.before[1], std::string(again) + "one may have been missed");
  const reading after = read(lines.after, false);
  CHECK(after.right);
  CHECK_EQ(after.missing, 0u);
}

TEST_CASE("pi parcels: a scanner that cannot be read, or a loop that is always late, is told again "
          "and again") {
  for (const fault what : {fault::late, fault::unanswered}) {
    parcel_bench on;
    harm it{&on, what, 0};
    it.done = true;
    it.gap = seconds(40);
    on.after(seconds(4), [&] {
      it.resting = it.every = true;
      it.done = false;
    });
    std::vector<std::size_t> asked;
    for (int second = 6; second < 40; second += 11)
      on.after(seconds(second), [&] { asked.push_back(read(list_of(on), false).asked); });
    on.after(seconds(38), [&] { it.resting = it.every = false; });
    const lists lines = harmed(false, it, on);
    REQUIRE(asked.size() == 4u);
    CHECK_EQ(asked[0], 1u);
    for (std::size_t at = 1; at < asked.size(); ++at) {
      CHECK(asked[at] > asked[at - 1]); // whoever scans meanwhile hears of it
      CHECK(asked[at] <= asked[at - 1] + 2);
    }
    const reading after = read(lines.after, false);
    CHECK(after.right);
    CHECK_EQ(after.missing, 0u);
  }
}

TEST_CASE("pi parcels: why the program cannot go on stays on the screen") {
  parcel_bench on;
  computer_type computer(on.chip);
  pi::text_screen<640, 360> screen(computer);
  screen.start();
  broken_scanner scanner;
  parcel_list list;
  bool runs = false; // a program that has ended switches the Pi off, and the screen with it
  on.after(seconds(3600), [&] {
    runs = !scanner.closed;
    on.stop.request_cancel();
  });
  computer.run(work(computer, scanner, screen.page(), list, on.stop.token()));
  CHECK(runs);
  CHECK(scanner.closed);
  CHECK_EQ(on.line(0), std::string(vtr::state_conflict(vtr::errc::closed).what()));
  CHECK(on.paper(0)[0] > on.paper(0)[2]); // red
}
