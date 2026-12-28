// usb::any_scanner over the simulated controller, behind a hub: lines, and each way in which one
// could come out wrong: two scanners at once, one that is pulled out, lost reports, no Enter, a
// line that is too long, a queue that is full. What is not given is told, in its turn.
#include "any_bench.hpp"

#include <array>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/any_scanner.hpp>

using namespace vtr;
using namespace any_bench;

namespace {

struct scan_bench : bench_of<usb::any_scanner<host, exec::executor>> {
  std::array<char, 40> room{};

  // The next line within a time in which everything that was typed has come, or why one was lost.
  task<std::string> line(time::duration within = seconds(5)) {
    io::cancel_source stop;
    typename exec::executor::deadline end(time, stop, time.now() + within);
    const auto got = co_await part.read_line(room, stop.token());
    if (!got)
      co_return "(none)";
    co_return got->good() ? std::string(got->text()) : "(" + name(got->why()) + ")";
  }
  // The rest of what waits, one after the other.
  task<std::string> lines() {
    std::string all;
    for (;;) {
      const std::string one = co_await line(seconds(20)); // a scanner is met anew in that
      if (one == "(none)")
        co_return all;
      all += (all.empty() ? "" : " ") + one;
    }
  }
  static std::string name(usb::line_loss why) {
    switch (why) {
    case usb::line_loss::none:
      return "none";
    case usb::line_loss::too_long:
      return "too long";
    case usb::line_loss::damaged:
      return "damaged";
    case usb::line_loss::unfinished:
      return "unfinished";
    case usb::line_loss::no_room:
      return "no room";
    case usb::line_loss::missed:
      return "missed";
    }
    return "?";
  }
};

} // namespace

TEST_CASE("usb any_scanner: whole lines, one after the other, also those from before the call") {
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    type(on.first, "4006381333931\n12\n");
    const auto first = co_await on.part.read_line(on.room);
    CHECK(first.good());
    CHECK_EQ(std::string(first.text()), "4006381333931");
    const auto second = co_await on.part.read_line(on.room);
    CHECK_EQ(std::string(second.text()), "12");
    type(on.first, "ab"); // half a line, before the call
    co_await on.sleep(seconds(1));
    std::string got = co_await on.line();
    CHECK_EQ(got, "(none)");
    type(on.first, "c\n");
    got = co_await on.line();
    CHECK_EQ(got, "abc");
    type(on.first, "\n\n7\n"); // an Enter alone is nothing
    got = co_await on.lines();
    CHECK_EQ(got, "7");
    CHECK_EQ(on.part.stats().lines, 4u);
    CHECK_EQ(on.part.stats().dropped(), 0u);
  }(b));
}

TEST_CASE("usb any_scanner: two scanners that type at once never mix their lines") {
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    for (int round = 0; round < 20; ++round) {
      type(on.first, "1111111\n");
      type(on.second, "222222222\n");
      const std::string got = co_await on.lines();
      CHECK_EQ(got, "1111111 222222222");
    }
  }(b));
}

TEST_CASE("usb any_scanner: one that is pulled out takes its half line with it, which is told") {
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    for (int round = 0; round < 12; ++round) { // more often than there are buffers
      const auto before = on.part.stats().damaged;
      type(on.first, "123");
      co_await on.sleep(milliseconds(500));
      on.hub.unplug(1);
      std::string got = co_await on.line(); // while somebody waits
      CHECK_EQ(got, "(damaged)");
      on.hub.plug(1, &on.first);
      type(on.first, "456\n789\n"); // it goes on where it was
      got = co_await on.lines();
      CHECK_EQ(got, "(damaged) 789");
      const auto missed = on.part.stats().missed;
      on.hub.unplug(1); // with nothing begun: its last reads fail as those of a lost scan do
      got = co_await on.line();
      CHECK_EQ(got, "(missed)");
      CHECK_EQ(on.part.stats().missed, missed + 1);
      on.hub.plug(1, &on.first);
      co_await on.sleep(seconds(5)); // whoever begins later begins a number
      type(on.first, "42\n");
      got = co_await on.lines();
      CHECK_EQ(got, "42");
      CHECK_EQ(on.part.stats().damaged, before + 2);
    }
  }(b));
}

namespace {

// Something between two digits that makes a number uncertain.
struct flaw {
  const char* what;
  void (*types)(keyboard_model&);
};
constexpr flaw flaws[] = {
    {"a short report", [](keyboard_model& k) { k.reports.emplace_back(4, std::byte{0}); }},
    {"too many keys at once", [](keyboard_model& k) { k.press(0, {1, 1, 1, 1, 1, 1}); }},
    {"a key without a character", [](keyboard_model& k) { k.type(f1); }},
    {"Escape", [](keyboard_model& k) { k.type(escape); }},
    {"a key with Control",
     [](keyboard_model& k) {
       k.press(left_control, {key_a});
       k.press(0, {});
     }},
    {"a character by its number",
     [](keyboard_model& k) {
       k.press(left_alt, {});
       k.press(left_alt, {pad_0});
       k.press(left_alt, {});
       k.press(0, {});
     }},
    {"two keys in one report",
     [](keyboard_model& k) {
       k.press(0, {key_1, key_a});
       k.press(0, {});
     }},
};

} // namespace

TEST_CASE("usb any_scanner: a line in which something is lost or unclear is told, and not given") {
  for (const flaw& f : flaws) {
    scan_bench b;
    b.run([](scan_bench& on, const flaw& of) -> task<void> {
      type(on.first, "12");
      of.types(on.first);
      type(on.first, "34\n56\n");
      const std::string got = co_await on.lines();
      if (got != "(damaged) 56")
        std::fprintf(stderr, "  %s: %s\n", of.what, got.c_str());
      CHECK_EQ(got, "(damaged) 56");
      CHECK_EQ(on.part.stats().damaged, 1u);
      CHECK_EQ(on.part.stats().lines, 1u);
    }(b, f));
  }
}

TEST_CASE("usb any_scanner: reads that fail one after the other, anywhere in two scans, give no "
          "wrong number and hide no scan") {
  int damaged = 0;
  for (unsigned lost = 1; lost <= 18; ++lost)  // up to a whole scan and more
    for (std::size_t at = 0; at <= 20; ++at) { // of the 20 reports of two scans
      scan_bench b;
      b.run([](scan_bench& on, unsigned losses, std::size_t from, int& out) -> task<void> {
        type(on.first, "1234\n5678\n");
        const std::size_t all = on.first.reports.size();
        while (on.first.reports.size() > all - from)
          co_await on.sleep(milliseconds(1));
        on.first.lose_next = losses;
        const std::string got = co_await on.lines();
        const bool first = got.starts_with("1234"), second = got.ends_with("5678");
        // Whatever is no line was told: one report that is missing after the first scan's Enter is
        // the key's way up, and hides nothing.
        const bool told = got.contains("(damaged)") || got.contains("(missed)");
        std::string rest = got;
        for (const std::string_view known : {"1234", "5678", "(damaged)", "(missed)", " "})
          for (std::size_t i; (i = rest.find(known)) != std::string::npos;)
            rest.erase(i, known.size());
        if (!rest.empty() || (!(first && second) && !told))
          std::fprintf(stderr, "  %u lost from %zu on: %s\n", losses, from, got.c_str());
        CHECK_EQ(rest, "");
        CHECK((first && second) || told);
        out += told;
      }(b, lost, at, damaged));
    }
  CHECK(damaged > 300); // else this has shown nothing
}

TEST_CASE("usb any_scanner: the way up of the last Enter that is lost is not told as a scan") {
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    type(on.first, "12\n");
    std::string got = co_await on.line();
    CHECK_EQ(got, "12");
    CHECK_EQ(on.first.reports.size(), 1u);
    on.first.lose_next = 1;
    got = co_await on.line(seconds(9));
    CHECK_EQ(got, "(none)");
    CHECK_EQ(on.first.lose_next, 0u);
    type(on.first, "34\n56\n"); // the first digit may be what was lost
    got = co_await on.line();
    CHECK_EQ(got, "(damaged)");
    got = co_await on.line();
    CHECK_EQ(got, "56");
    on.first.lose_next = 1;
    got = co_await on.line(seconds(11));
    CHECK_EQ(got, "(none)");
    CHECK_EQ(on.first.lose_next, 0u);
    type(on.first, "78\n"); // and is not any more
    got = co_await on.lines();
    CHECK_EQ(got, "78");
    CHECK_EQ(on.part.stats().faults, 2u);  // for whoever repairs the box
    for (int more = 0; more < 5; ++more) { // a cable that is dying, and nobody scans
      on.first.press(0, {});
      on.first.lose_next = 1;
      got = co_await on.line(seconds(3));
      CHECK_EQ(got, "(none)");
    }
    CHECK_EQ(on.part.stats().faults, 7u);
  }(b));
}

TEST_CASE("usb any_scanner: reads that fail after a line was given are no cut scan, only a chance "
          "that one was missed") {
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    type(on.first, "12\n");
    std::string got = co_await on.line();
    CHECK_EQ(got, "12");
    type(on.first, "34\n");
    on.first.lose_next = static_cast<unsigned>(on.first.reports.size()); // all of it
    const time::instant scanned = on.time.now();
    got = co_await on.line();
    CHECK_EQ(got, "(missed)");
    CHECK((on.time.now() - scanned).ns < seconds(2).ns);
    CHECK_EQ(on.part.stats().missed, 1u);
    CHECK_EQ(on.part.stats().dropped(), 0u); // nobody knows of a line
    co_await on.sleep(usb::typed_lines::patience);
    type(on.first, "34\n"); // so long after it a line that begins is whole
    got = co_await on.lines();
    CHECK_EQ(got, "34");
  }(b));
}

TEST_CASE("usb any_scanner: what was missed while nobody reads meanwhile is told before the next "
          "line") {
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    type(on.first, "12\n");
    on.first.lose_next = static_cast<unsigned>(on.first.reports.size());
    co_await on.sleep(usb::typed_lines::patience + seconds(2)); // the program is busy
    type(on.first, "34\n");
    co_await on.sleep(seconds(1));
    const std::string got = co_await on.lines();
    CHECK_EQ(got, "(missed) 34");
  }(b));
}

TEST_CASE("usb any_scanner: one of which each read fails is told at once, and every ten seconds") {
  for (const std::string_view before : {"", "12"}) { // at rest, and in the middle of a scan
    scan_bench b;
    b.run([](scan_bench& on, std::string_view begun) -> task<void> {
      type(on.first, begun);
      co_await on.sleep(milliseconds(500));
      on.first.lose_next = 1'000'000;
      const time::instant from = on.time.now();
      const auto fail = [&] { // the wire is bad, whether somebody scans or not
        while (on.first.reports.size() < 20'000)
          on.first.press(0, {});
      };
      fail();
      std::string got = co_await on.line();
      CHECK_EQ(got, begun.empty() ? "(missed)" : "(damaged)");
      CHECK((on.time.now() - from).ns < milliseconds(1500).ns);
      for (int more = 0; more < 5; ++more) {
        fail();
        const time::instant last = on.time.now();
        got = co_await on.line(seconds(12));
        CHECK_EQ(got, "(missed)");
        CHECK((on.time.now() - last).ns >= seconds(9).ns);
      }
      CHECK(on.first.lose_next > 0);
      on.first.lose_next = 0;
      on.first.reports.clear();
      got = co_await on.line(seconds(12)); // the last of it
      co_await on.sleep(usb::typed_lines::patience);
      type(on.first, begun.empty() ? "34\n" : "\n34\n"); // what was begun ends with an Enter
      got = co_await on.lines();
      CHECK_EQ(got, "34");
    }(b, before));
  }
}

TEST_CASE("usb any_scanner: what is typed after a fault is told in time, whoever waits already") {
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    on.first.press(0, {});
    on.first.press(0, {});
    on.first.press(0, {});
    on.first.lose_next = 2;
    std::string got = co_await on.line();
    CHECK_EQ(got, "(missed)");
    on.first.press(0, {});
    on.first.lose_next = 1; // from here it would be told in ten seconds
    on.world.after(milliseconds(500), [&on] { type(on.first, "12"); });
    const time::instant from = on.time.now();
    got = co_await on.line(seconds(20));
    CHECK_EQ(got, "(damaged)");
    CHECK((on.time.now() - from).ns < seconds(2).ns);
  }(b));
}

TEST_CASE("usb any_scanner: a scan whose Enter is lost is told a second later, and the next one "
          "at its own") {
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    type(on.first, "12");
    co_await on.sleep(milliseconds(200));
    type(on.first, "\n");
    on.first.lose_next = 2;
    const time::instant lost = on.time.now();
    std::string got = co_await on.line();
    CHECK_EQ(got, "(damaged)");
    CHECK((on.time.now() - lost).ns < seconds(2).ns);
    type(on.first, "34\n");
    got = co_await on.line();
    CHECK_EQ(got, "(damaged)"); // it may be the end of the first
    type(on.first, "56\n");
    got = co_await on.lines();
    CHECK_EQ(got, "56");
    CHECK_EQ(on.part.stats().damaged, 2u);
  }(b));
}

namespace {

// Types `what`, of which the last report that has a key is lost, and the one after it.
task<void> cut(scan_bench& on, std::string_view what) {
  type(on.first, what);
  while (on.first.reports.size() > 2)
    co_await on.sleep(milliseconds(1));
  on.first.lose_next = 2;
  const std::string got = co_await on.line();
  CHECK_EQ(got, "(damaged)");
}

} // namespace

TEST_CASE("usb any_scanner: a scan whose Enter was lost is given when it is scanned again once") {
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    for (const std::string_view code : {"400638133393", "123456"})
      for (const auto after : {milliseconds(10), milliseconds(30'000)}) {
        co_await cut(on, std::string(code) + "\n");
        co_await on.sleep(after);
        type(on.first, std::string(code) + "\n78\n");
        const std::string got = co_await on.lines();
        CHECK_EQ(got, std::string(code) + " 78");
      }
    CHECK_EQ(on.part.stats().damaged, 4u);
    CHECK_EQ(on.part.stats().lines, 8u);
  }(b));
}

TEST_CASE("usb any_scanner: the rest of a number is never given, wherever a key of it was lost") {
  // Somebody who types stops for a moment there, or a scanner that sends by radio does.
  static constexpr std::string_view number = "40063813339311234567";
  for (std::size_t at = 1; at < number.size(); ++at) {
    scan_bench b;
    b.run([](scan_bench& on, std::size_t lost) -> task<void> {
      co_await cut(on, number.substr(0, lost + 1));
      type(on.first, number.substr(lost + 1));
      type(on.first, "\n78\n");
      const std::string got = co_await on.lines();
      if (lost + 1 == number.size()) // the rest is an Enter alone, which is told already
        CHECK_EQ(got, "78");
      else
        CHECK_EQ(got, "(damaged) 78");
    }(b, at));
  }
}

TEST_CASE(
    "usb any_scanner: what is typed after a cut line is the same line only when it is whole") {
  struct row {
    const char* what;
    std::string_view cut; // its last key is lost
    std::string_view then;
    unsigned lost = 0; // reports of `then`, from its third digit on
    bool escapes = false;
  };
  constexpr row rows[] = {
      {"another code", "123456\n", "123457\n"},
      {"a longer one", "123456\n", "1234567\n"},
      {"a shorter one", "123456\n", "12345\n"},
      {"fewer characters than are sure", "12345\n", "12345\n"},
      {"two that lost a digit each", "1111111", "1111111\n", 2},
      {"one with a key that types nothing", "123456\n", "123456\n", 0, true},
      {"a correction of the first", "1234567", "\b7123457\n"},
  };
  for (const row& r : rows) {
    scan_bench b;
    b.run([](scan_bench& on, const row& of) -> task<void> {
      co_await cut(on, of.cut);
      for (const char c : of.then)
        if (c == '\b')
          on.first.type(backspace);
        else
          type(on.first, std::string_view(&c, 1));
      if (of.lost != 0) {
        const std::size_t all = on.first.reports.size();
        while (on.first.reports.size() > all - 4)
          co_await on.sleep(milliseconds(1));
        on.first.lose_next = of.lost;
      }
      if (of.escapes) {
        const std::size_t all = on.first.reports.size();
        while (on.first.reports.size() > all - 4)
          co_await on.sleep(milliseconds(1));
        on.first.reports.insert(on.first.reports.begin(),
                                {usb::testing::bytes(4, std::byte{0})}); // too short
      }
      const std::string got = co_await on.lines();
      if (got != "(damaged)")
        std::fprintf(stderr, "  %s: %s\n", of.what, got.c_str());
      CHECK_EQ(got, "(damaged)");
    }(b, r));
  }
}

TEST_CASE("usb any_scanner: a number typed by hand that repeats itself after a pause is no scan "
          "again") {
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    type(on.first, "123456");
    std::string got = co_await on.line(seconds(12));
    CHECK_EQ(got, "(unfinished)"); // nothing was lost: it is 123456123456
    type(on.first, "123456\n");
    got = co_await on.lines();
    CHECK_EQ(got, "(damaged)");
  }(b));
}

TEST_CASE("usb any_scanner: a code without an Enter is told, each time, and never given") {
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    type(on.first, "12");
    const time::instant scanned = on.time.now();
    std::string got = co_await on.line(seconds(30));
    CHECK_EQ(got, "(unfinished)");
    CHECK((on.time.now() - scanned).ns >= usb::typed_lines::patience.ns);
    CHECK((on.time.now() - scanned).ns < (usb::typed_lines::patience + seconds(1)).ns);
    type(on.first, "34");
    const time::instant rest = on.time.now();
    got = co_await on.line(seconds(30));
    CHECK_EQ(got, "(damaged)");
    CHECK((on.time.now() - rest).ns < seconds(2).ns); // nothing good can come of it
    type(on.first, "\n78\n");                         // it is told already
    got = co_await on.lines();
    CHECK_EQ(got, "78");
    CHECK_EQ(on.part.stats().unfinished, 1u);
    CHECK_EQ(on.part.stats().damaged, 1u);
  }(b));
}

TEST_CASE("usb any_scanner: a number that is typed by hand, with a key every five seconds") {
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    std::string got;
    for (const char c : std::string_view("1234")) {
      type(on.first, std::string_view(&c, 1));
      got = co_await on.line(seconds(5)); // somebody waits, who would be told
      CHECK_EQ(got, "(none)");
    }
    type(on.first, "\n");
    got = co_await on.lines();
    CHECK_EQ(got, "1234");
    type(on.first, "1");
    on.first.type(backspace); // nothing is left of it: nobody is told
    got = co_await on.line(seconds(30));
    CHECK_EQ(got, "(none)");
  }(b));
}

TEST_CASE("usb any_scanner: an Enter in one report with a digit gives neither line") {
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    type(on.first, "12");
    on.first.press(0, {enter, key_1}); // which came first?
    on.first.press(0, {});
    type(on.first, "34\n56\n");
    const std::string got = co_await on.lines();
    CHECK_EQ(got, "(damaged) (damaged) 56");
  }(b));
}

TEST_CASE("usb any_scanner: Backspace, a number pad, capitals, and locks that change nothing") {
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    on.first.type(backspace); // nothing to take back
    type(on.first, "129");
    on.first.type(backspace);
    type(on.first, "3\n");
    on.first.type(num_lock);
    on.first.type(pad_1);
    on.first.type(pad_0);
    on.first.type(pad_enter);
    on.first.press(left_shift, {});
    on.first.press(left_shift, {key_a});
    on.first.press(left_shift, {});
    on.first.press(0, {});
    type(on.first, "b\n");
    const std::string got = co_await on.lines();
    CHECK_EQ(got, "123 10 Ab");
    CHECK_EQ(on.part.stats().dropped(), 0u);
  }(b));
}

TEST_CASE("usb any_scanner: a line that is too long is told, and the next one given") {
  constexpr std::size_t most = usb::typed_lines::most_characters;
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    const std::string full(on.room.size(), '2');
    type(on.first, std::string(on.room.size() + 1, '1') + "\n" + full + "\n");
    std::string got = co_await on.lines();
    CHECK_EQ(got, "(too long) " + full);
    type(on.first, std::string(most + 1, '3') + "\n45\n");
    got = co_await on.lines();
    CHECK_EQ(got, "(too long) 45");
    CHECK_EQ(on.part.stats().too_long, 2u);
    std::array<char, 2 * most> large{}; // the reader's room is not what cuts these
    type(on.first, std::string(most + 1, '5') + "\n" + std::string(most, '6') + "\n");
    const auto cut = co_await on.part.read_line(large);
    CHECK(cut.why() == usb::line_loss::too_long);
    CHECK_EQ(cut.text().size(), 0u);
    const auto whole = co_await on.part.read_line(large);
    CHECK_EQ(std::string(whole.text()), std::string(most, '6'));
    CHECK_EQ(on.part.stats().too_long, 3u);
    type(on.first, std::string(most + 1, '7')); // and no Enter
    got = co_await on.line();
    CHECK_EQ(got, "(too long)");
  }(b));
}

TEST_CASE("usb any_scanner: lines that nobody reads are lost whole when the queue is full, which "
          "is told once") {
  constexpr std::size_t length = 7, fit = usb::typed_lines::room / (length + 1);
  static_assert(usb::typed_lines::room % (length + 1) == 0);
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    const auto number = [](std::size_t n) { return std::to_string(1'000'000 + n); };
    for (int round = 0; round < 3; ++round) { // the queue goes round
      const auto lost = on.part.stats().no_room;
      for (std::size_t n = 0; n < fit + 5; ++n)
        type(on.first, number(n) + "\n");
      co_await on.sleep(seconds(60));
      CHECK_EQ(on.part.stats().no_room, lost + 5);
      std::string got;
      for (std::size_t n = 0; n < fit; ++n) {
        got = co_await on.line();
        CHECK_EQ(got, number(n));
      }
      got = co_await on.lines();
      CHECK_EQ(got, "(no room)");
      type(on.second, "99\n");
      got = co_await on.lines();
      CHECK_EQ(got, "99");
    }
  }(b));
}

TEST_CASE("usb any_scanner: a line that fits exactly waits, one whose Enter does not is lost") {
  static constexpr std::size_t half = usb::typed_lines::most_characters - 1; // 128 with its Enter
  static constexpr std::size_t fit = usb::typed_lines::room / (half + 1);
  static_assert(usb::typed_lines::room % (half + 1) == 0);
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    for (std::size_t n = 0; n + 1 < fit; ++n)
      type(on.first, std::string(half, '1') + "\n");
    type(on.first, std::string(half, '3') + "\n");
    type(on.first, "2\n"); // one too many
    co_await on.sleep(seconds(60));
    CHECK_EQ(on.part.stats().no_room, 1u);
    CHECK_EQ(on.part.stats().lines, fit);
    std::array<char, half + 1> large{};
    std::string last;
    for (std::size_t n = 0; n < fit; ++n) {
      const auto one = co_await on.part.read_line(large);
      last = std::string(one.text());
    }
    CHECK_EQ(last, std::string(half, '3'));
    last = co_await on.lines();
    CHECK_EQ(last, "(no room)");
    for (std::size_t n = 0; n + 1 < fit; ++n)
      type(on.first, std::string(half, '1') + "\n");
    type(on.first, std::string(half + 1, '4') + "\n"); // a character too many, with its Enter
    co_await on.sleep(seconds(60));
    CHECK_EQ(on.part.stats().no_room, 2u);
  }(b));
}

namespace {

// A keyboard of which a test says what its driver has counted.
struct counted_keyboard {
  usb::hid::keyboard_stats counted{};
  std::vector<usb::hid::key_event> keys{};
  [[nodiscard]] const usb::hid::keyboard_stats& stats() const noexcept { return counted; }
  std::optional<usb::hid::key_event> next() {
    if (keys.empty())
      return std::nullopt;
    const auto key = keys.front();
    keys.erase(keys.begin());
    return key;
  }
  void press(std::uint8_t usage) {
    ++counted.reports;
    keys.push_back({usage, true, 0, 0});
  }
};
struct still_clock {
  time::instant at{};
  [[nodiscard]] time::instant now() const noexcept { return at; }
};

} // namespace

TEST_CASE("usb any_scanner: two doubts are a loss, also when both are seen in one look") {
  constexpr std::uint8_t digit = 0x1e, line_end = 0x28;
  for (const unsigned doubts : {1u, 2u, 3u})
    for (const bool at_once : {false, true}) {
      usb::typed_lines lines;
      usb::typed_lines::part of;
      counted_keyboard keys;
      still_clock clock{time::instant{} + seconds(100)};
      const auto look = [&] { lines.take(of, usb::socket{}, keys, clock); };
      for (const std::uint8_t usage : {digit, digit}) {
        keys.press(usage);
        look();
      }
      for (unsigned n = 0; n < doubts; ++n) {
        ++keys.counted.doubts;
        if (!at_once)
          look();
      }
      look();
      for (const std::uint8_t usage : {digit, line_end}) {
        keys.press(usage);
        look();
      }
      std::array<char, 40> room{};
      const auto line = lines.next(room);
      REQUIRE(line.has_value());
      CHECK_EQ(line->good(), doubts == 1);
      CHECK_EQ(lines.stats.doubts, std::uint64_t{doubts});
      lines.gone(of);
    }
}

TEST_CASE("usb any_scanner: forget() leaves only what is typed from then on") {
  scan_bench b;
  b.run([](scan_bench& on) -> task<void> {
    type(on.first, "12\n");
    co_await on.sleep(seconds(1));
    on.part.forget();
    type(on.first, "34\n");
    const std::string got = co_await on.lines();
    CHECK_EQ(got, "34");
  }(b));
}

TEST_CASE("usb any_scanner: what is typed into its start is told as lost, the next one is given") {
  for (const std::string_view rest : {"456\n789\n", "\n789\n"}) { // of what it typed before
    scan_bench b;
    type(b.first, rest);
    b.run([](scan_bench& on) -> task<void> {
      const std::string got = co_await on.lines();
      CHECK_EQ(got, "(damaged) 789");
      CHECK_EQ(on.part.stats().damaged, 1u);
    }(b));
  }
}
