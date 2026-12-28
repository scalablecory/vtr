// That the answer of serial::port's ask() belongs to its question: each way in which one can be
// left over for the next question, and a wire on which all of them happen at random.
#include <algorithm>
#include <array>
#include <coroutine>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/serial/port.hpp>
#include <vtr/serial/testing/sim_receiver.hpp>
#include <vtr/sim/search.hpp>
#include <vtr/sim/test_bench.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

namespace serial = vtr::serial;
using vtr::task;
using vtr::time::duration;
using vtr::time::instant;
using vtr::time::microseconds;
using vtr::time::milliseconds;
using vtr::time::seconds;

namespace {

// The simulated UART, and when the port last gave it the first character of a question.
struct noting_wire : serial::testing::sim_receiver {
  explicit noting_wire(const vtr::sim::world& of) : in(&of) {}
  void send(char letter) noexcept {
    if (letter == 'Q')
      asked = in->now();
    serial::testing::sim_receiver::send(letter);
  }
  const vtr::sim::world* in;
  instant asked{};
};

// A device that is asked, on a wire of 9600 baud.
struct table {
  vtr::sim::test_bench own{1};
  vtr::sim::test_bench& on;
  noting_wire wire{on.world};
  serial::port<noting_wire&> port;

  table() : table(own) {}
  explicit table(vtr::sim::test_bench& bench)
      : on(bench), port(vtr::time::clock_ref(bench.clock), wire) {
    wire.rate = 9'600;
    wire.sends_in_time(on.world);
    port.start();
  }
  ~table() { port.stop(); }

  void run(task<void> work) { on.run(std::move(work), port); }
  void after(duration later, std::string text) {
    on.world.after(later, [this, text] { wire.sends(on.world, text); });
  }
  // Whoever asks "Q1" gets "A1" so much later.
  void answers(duration later) {
    wire.on_line = [this, later](std::string_view question) {
      after(later, "A" + std::string(question.substr(1)) + "\r\n");
    };
  }
  // The answer, "nothing", or why it was not asked.
  task<std::string> ask(std::string question, duration patience) {
    std::array<char, 40> room;
    try {
      const auto line = co_await port.ask(on.loop, question, room, patience);
      co_return line ? std::string(*line) : std::string("nothing");
    } catch (const vtr::io_failure& why) {
      if (why.is(serial::ask_error::never_quiet))
        co_return "never quiet";
      if (why.is(serial::write_error::stands_still))
        co_return "stands still";
    } catch (const vtr::state_conflict&) {
      co_return "closed";
    }
    co_return "?";
  }
  task<void> note(std::string question, duration patience, std::string& answer) {
    answer = co_await ask(std::move(question), patience);
  }
  task<void> sleep(duration time_long) { (void)co_await on.loop.sleep_for(time_long); }
  // As a program that paints: the world goes on, and nobody looks at the port.
  void holds_the_loop(duration time_long) {
    for (const instant until = on.world.now() + time_long; on.world.now() < until;)
      on.world.wait(until);
  }
};

// A coroutine that runs at once, and that the test destroys while it waits, or at its end.
struct leaves {
  struct promise_type : vtr::async_frame {
    leaves get_return_object() noexcept {
      return {std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    std::suspend_never initial_suspend() noexcept { return {}; }
    std::suspend_always final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    void unhandled_exception() noexcept { std::abort(); }
  };
  std::coroutine_handle<promise_type> handle;
};
leaves begin(task<void> work) { co_await std::move(work); }

} // namespace

TEST_CASE("serial ask: the answer to a question whose task is gone is not the next one's") {
  for (const int gone_after : {1, 5, 12, 40, 60, 90, 120, 160}) {
    table at;
    at.answers(milliseconds(50));
    at.run([](table& t, int gone) -> task<void> {
      co_await t.sleep(seconds(1));
      std::string first = "gone", second;
      const leaves one = begin(t.note("Q1\r\n", milliseconds(200), first));
      t.on.loop.spawn(t.note("Q2\r\n", milliseconds(200), second));
      co_await t.sleep(milliseconds(gone));
      one.handle.destroy();
      co_await t.sleep(seconds(1));
      CHECK_EQ(second, "A2");
      CHECK_EQ(first, gone < 60 ? "gone" : "A1");
    }(at, gone_after));
  }
}

TEST_CASE("serial ask: nor is one whose port was stopped and started") {
  table at;
  at.answers(milliseconds(150));
  at.run([](table& t) -> task<void> {
    co_await t.sleep(seconds(1));
    std::string first;
    t.on.loop.spawn(t.note("Q1\r\n", milliseconds(400), first));
    co_await t.sleep(milliseconds(20));
    t.port.stop();
    t.port.start();
    CHECK_EQ(co_await t.ask("Q2\r\n", milliseconds(400)), "A2");
    CHECK_EQ(first, "closed");
  }(at));
}

TEST_CASE("serial ask: a question that lay in a UART that stood still has its patience from then") {
  table at;
  at.answers(milliseconds(150));
  at.run([](table& t) -> task<void> {
    co_await t.sleep(seconds(1));
    t.wire.stands_still = true;
    CHECK_EQ(co_await t.ask("Q1\r\n", milliseconds(200)), "stands still");
    CHECK_EQ(co_await t.ask("Q2\r\n", milliseconds(200)), "stands still");
    CHECK_EQ(t.wire.waits(), 4u); // the first one alone
    co_await t.sleep(seconds(5));
    t.wire.goes_on();
    CHECK_EQ(co_await t.ask("Q3\r\n", milliseconds(200)), "A3");
    CHECK_EQ(t.wire.heard, "Q1\r\nQ3\r\n");
  }(at));
}

TEST_CASE("serial ask: one that was left in a UART that stood still, and has no end, is owed for a "
          "while") {
  table at;
  at.run([](table& t) -> task<void> {
    co_await t.sleep(seconds(1));
    t.wire.stands_still = true;
    CHECK_EQ(co_await t.ask("Q1\r\n", duration::max()), "stands still");
    t.answers(milliseconds(100));
    t.wire.on_line = [answer = t.wire.on_line](std::string_view question) {
      if (question != "Q1")
        answer(question);
    };
    t.wire.goes_on();
    const instant began = t.on.world.now();
    CHECK_EQ(co_await t.ask("Q2\r\n", seconds(1)), "A2");
    CHECK(t.on.world.now() - began >= serial::longest_owed);
    CHECK(t.on.world.now() - began <= serial::longest_owed + milliseconds(300));
  }(at));
}

TEST_CASE("serial ask: an answer that came while the loop was busy is not the next one's") {
  for (const int busy : {13, 20, 50, 300}) { // it comes 10 ms after the first one's patience
    table at;
    at.answers(milliseconds(210));
    at.run([](table& t, int paints) -> task<void> {
      co_await t.sleep(seconds(1));
      CHECK_EQ(co_await t.ask("Q1\r\n", milliseconds(200)), "nothing");
      t.holds_the_loop(milliseconds(paints));
      CHECK_EQ(co_await t.ask("Q2\r\n", milliseconds(400)), "A2");
    }(at, busy));
  }
}

TEST_CASE("serial ask: a late answer costs the next question, and no other") {
  table at;
  int asked = 0;
  at.wire.on_line = [&](std::string_view question) { // the first takes too long, all others 180 ms
    at.after(milliseconds(++asked == 1 ? 250 : 180),
             "A" + std::string(question.substr(1)) + "\r\n");
  };
  at.run([](table& t) -> task<void> {
    co_await t.sleep(seconds(1));
    CHECK_EQ(co_await t.ask("Q1\r\n", milliseconds(200)), "nothing");
    CHECK_EQ(co_await t.ask("Q2\r\n", milliseconds(200)), "A1"); // which no port can tell
    CHECK_EQ(co_await t.ask("Q3\r\n", milliseconds(200)), "A3");
    CHECK_EQ(co_await t.ask("Q4\r\n", milliseconds(200)), "A4");
  }(at));
}

TEST_CASE("serial ask: the second line of an answer is nobody's") {
  for (const int gap : {0, 5, 20, 90}) {
    table at;
    at.wire.on_line = [&at, gap](std::string_view question) {
      const std::string name(question.substr(1));
      at.after(milliseconds(30), "A" + name + "\r\n");
      at.after(milliseconds(35 + gap), "gross" + name + "\r\n");
    };
    at.run([](table& t) -> task<void> {
      co_await t.sleep(seconds(1));
      CHECK_EQ(co_await t.ask("Q1\r\n", milliseconds(500)), "A1");
      CHECK_EQ(co_await t.ask("Q2\r\n", milliseconds(500)), "A2");
      CHECK_EQ(co_await t.ask("Q3\r\n", milliseconds(500)), "A3");
    }(at));
  }
}

TEST_CASE("serial ask: a second line later than the pause is kept out by a longer pause") {
  for (const bool cured : {false, true}) {
    table at;
    if (cured) {
      at.port.stop();
      at.port.start({.pause = milliseconds(200)});
    }
    at.wire.on_line = [&at](std::string_view question) {
      const std::string name(question.substr(1));
      at.after(milliseconds(60), "A" + name + "\r\n");
      at.after(milliseconds(210), "gross" + name + "\r\n");
    };
    at.run([](table& t, bool right) -> task<void> {
      co_await t.sleep(seconds(1));
      CHECK_EQ(co_await t.ask("Q1\r\n", milliseconds(500)), "A1");
      CHECK_EQ(co_await t.ask("Q2\r\n", milliseconds(500)), right ? "A2" : "gross1");
      CHECK_EQ(co_await t.ask("Q3\r\n", milliseconds(500)) == "A3", right);
    }(at, cured));
  }
}

TEST_CASE("serial ask: a long patience holds the wire only while its question waits, and a little "
          "longer when there is a doubt") {
  for (const duration patience : {seconds(600), duration::max()}) {
    table at;
    int asked = 0;
    at.wire.on_line = [&](std::string_view question) { // the first question has no answer
      if (++asked > 1)
        at.after(milliseconds(100), "A" + std::string(question.substr(1)) + "\r\n");
    };
    at.run([](table& t, duration long_one) -> task<void> {
      co_await t.sleep(seconds(1));
      CHECK_EQ(co_await t.ask("Q1\r\n", seconds(2)), "nothing");
      const instant began = t.on.world.now();
      CHECK_EQ(co_await t.ask("Q2\r\n", long_one), "A2");
      CHECK_EQ(co_await t.ask("Q3\r\n", seconds(2)), "A3");
      CHECK(t.on.world.now() - began >= serial::longest_owed);
      CHECK(t.on.world.now() - began <= serial::longest_owed + milliseconds(300));
    }(at, patience));
  }
}

TEST_CASE("serial ask: a question without an end that was given up is owed for a while, over a "
          "start too") {
  for (const bool answers : {false, true}) {
    table at;
    int asked = 0;
    at.wire.on_line = [&](std::string_view question) {
      if (++asked > 1 || answers)
        at.after(asked == 1 ? seconds(8) : milliseconds(100),
                 "A" + std::string(question.substr(1)) + "\r\n");
    };
    at.run([](table& t, bool late) -> task<void> {
      co_await t.sleep(seconds(1));
      std::string first = "gone";
      const leaves one = begin(t.note("Q1\r\n", duration::max(), first));
      co_await t.sleep(milliseconds(50));
      one.handle.destroy();
      t.port.stop();
      t.port.start();
      const instant began = t.on.world.now();
      CHECK_EQ(co_await t.ask("Q2\r\n", seconds(1)), "A2");
      CHECK(t.on.world.now() - began >= (late ? seconds(8) : milliseconds(9'900)));
      CHECK(t.on.world.now() - began <= (late ? milliseconds(8'300) : milliseconds(10'300)));
      CHECK_EQ(first, "gone");
    }(at, answers));
  }
}

TEST_CASE("serial ask: without an end to its patience it still says that the wire is never quiet") {
  table at;
  std::function<void()> noise = [&] {
    at.wire.arrives({0, serial::flaw::damaged});
    if (at.on.world.now() < instant{} + seconds(20))
      at.on.world.after(milliseconds(90), noise);
  };
  noise();
  at.run([](table& t) -> task<void> {
    CHECK_EQ(co_await t.ask("Q1\r\n", duration::max()), "never quiet");
    CHECK(t.on.world.now() <= instant{} + serial::longest_owed + milliseconds(300));
  }(at));
}

TEST_CASE("serial ask: a device that sends something behind its line's end answers each time") {
  for (const std::string_view behind : {"\x03", "> ", "\x03\r", "\n"}) {
    table at;
    at.wire.on_line = [&at, behind](std::string_view question) {
      at.after(milliseconds(30),
               "A" + std::string(question.substr(1)) + "\r\n" + std::string(behind));
    };
    at.run([](table& t) -> task<void> {
      for (int n = 1; n < 6; ++n) {
        co_await t.sleep(milliseconds(300 * (n % 3)));
        const std::string name = std::to_string(n);
        CHECK_EQ(co_await t.ask("Q" + name + "\r\n", milliseconds(500)), "A" + name);
      }
    }(at));
  }
}

TEST_CASE("serial ask: on a wire that is never quiet it says so in time, and a write goes on") {
  for (const bool noise : {false, true}) {
    table at;
    std::function<void()> chatter = [&] {
      if (noise)
        at.wire.arrives({0, serial::flaw::damaged});
      else
        at.wire.arrive_together("12.50 kg\r\n");
      if (at.on.world.now() < instant{} + seconds(4))
        at.on.world.after(milliseconds(90), chatter);
    };
    chatter();
    at.run([](table& t) -> task<void> {
      co_await t.sleep(seconds(1));
      const instant asked = t.on.world.now();
      std::string first;
      t.on.loop.spawn(t.note("Q1\r\n", milliseconds(500), first));
      co_await t.on.loop.yield();
      co_await t.port.write(t.on.loop, "label\r\n");
      CHECK_EQ(first, "never quiet");
      CHECK(t.on.world.now() - asked >= milliseconds(600)); // a pause and its patience
      CHECK(t.on.world.now() - asked <= milliseconds(720));
      CHECK_EQ(t.wire.heard, "label\r\n");
      co_await t.sleep(seconds(4));
      t.answers(milliseconds(20));
      CHECK_EQ(co_await t.ask("Q2\r\n", milliseconds(500)), "A2");
    }(at));
  }
}

TEST_CASE(
    "serial ask: a program that asks each second waits for nothing, and one that asks at once "
    "for the quiet") {
  table at;
  at.answers(milliseconds(20));
  at.run([](table& t) -> task<void> {
    std::vector<duration> took;
    for (const duration between : {seconds(1), seconds(1), milliseconds(0), milliseconds(60)}) {
      co_await t.sleep(between);
      const instant began = t.on.world.now();
      CHECK_EQ(co_await t.ask("Q1\r\n", seconds(1)), "A1");
      took.push_back(t.on.world.now() - began);
    }
    // 4 characters, 20 ms and 4 characters.
    for (const std::size_t rested : {0u, 1u})
      CHECK(took[rested] <= milliseconds(30));
    CHECK(took[2] >= milliseconds(120));
    CHECK(took[2] <= milliseconds(130));
    CHECK(took[3] >= milliseconds(60));
    CHECK(took[3] <= milliseconds(70));
  }(at));
}

TEST_CASE("serial ask: its failure has words") {
  CHECK_EQ(std::string_view(describe(serial::ask_error::never_quiet)),
           "something sends on the serial port all the time");
  CHECK(to_errc(serial::ask_error::never_quiet) == vtr::errc::timed_out);
}

namespace {

// What may happen on one wire.
struct habits {
  double late = 0;   // an answer comes after its patience, and within another one
  double silent = 0; // or not at all
  double second_line = 0, tail = 0, noise = 0;
  double leaves = 0;  // the task that asks is destroyed
  double busy = 0;    // the loop stands still
  double restart = 0; // the port is stopped, and started
  double still = 0;   // the UART's clock is off for a while
};

// A line of the device, "A17" say.
struct sent_line {
  std::string text;
  std::size_t question; // that it answers: a place in random_wire::heard
  instant whole;        // when its end arrives
  bool late;            // that is after the patience, by the device's own clock
};

// Tasks that ask "Q17" and so on, and a device that answers "A17", and behind it "B17".
struct random_wire {
  random_wire(vtr::sim::test_bench& bench, const habits& these) : at(bench), how(these) {
    auto& dice = bench.dice();
    constexpr std::array<std::uint32_t, 3> rates{2'400, 9'600, 115'200};
    at.wire.rate = rates[dice.below(rates.size())];
    at.wire.on_line = [this](std::string_view text) { hears(text); };
  }
  bool likely(double chance) { return at.on.dice().chance(chance); }
  duration up_to(std::uint64_t ms) {
    return microseconds(static_cast<std::int64_t>(at.on.dice().below(ms * 1'000 + 1)));
  }
  duration sending(std::string_view text) const {
    return serial::testing::character_time(at.wire.rate) * static_cast<std::int64_t>(text.size());
  }

  void hears(std::string_view text) {
    const auto found = text.rfind('Q'); // behind what a cut text left
    if (found == std::string_view::npos)
      return;
    const std::string name(text.substr(found + 1));
    // Two late ones in a row, or one that is later than another patience, may cost more than one
    // question: the port cannot know which of the two is still to come.
    const bool may_be_late =
        lines.empty() || !lines.back().late || lines.back().question + 1 != heard.size();
    const std::size_t question = heard.size();
    heard.push_back(name);
    if (likely(how.silent))
      return;
    const duration patience = milliseconds(patience_ms);
    const duration takes = sending("A" + name + "\r\n");
    const duration in_time = patience - takes - milliseconds(5); // whole within its patience
    duration later = up_to(static_cast<std::uint64_t>(in_time.ns / 1'000'000));
    if (may_be_late && likely(how.late))
      later = in_time + up_to(patience_ms - 5); // or within another one
    std::string tail = likely(how.tail) ? (likely(0.5) ? "\x03" : "> ") : "";
    at.after(later, "A" + name + "\r\n" + tail);
    const instant now = at.on.world.now();
    lines.push_back({"A" + name, question, now + later + takes, later + takes > patience});
    if (likely(how.second_line)) {
      const duration gap = up_to(80);
      const duration both = later + takes + gap + takes;
      if (both >= patience + patience || (both > patience && !may_be_late))
        return;
      at.after(later + takes + gap, "B" + name + "\r\n");
      lines.push_back({"B" + name, question, now + both, both > patience});
    }
  }

  // One question, and the rule. Its answer; or, for one question and no more, a line that was late
  // for the question just before it, and whole after this one was given to the UART.
  task<void> asks(int number) {
    const std::string name = std::to_string(number);
    const std::string got = co_await at.ask("Q" + name + "\r\n", milliseconds(patience_ms));
    const instant given = at.wire.asked;
    ++ended;
    at.on.note("Q{} -> {}", number, got);
    if (got == "nothing" || got == "closed" || got == "stands still" || got == "never quiet")
      co_return;
    // Noise may cost the first line; then the tail begins the second: "> B17".
    const auto from = std::ranges::find_if(
        lines, [&](const sent_line& each) { return got.ends_with(each.text); });
    at.on.must(from != lines.end(), "Q{} got {}, which nobody sent", number, got);
    const std::string& of = heard[from->question];
    if (of == name) {
      ++answered;
      co_return;
    }
    at.on.must(from->late, "Q{} got {}, which was in time for its own", number, got);
    at.on.must(from->whole >= given, "Q{} got {}, which was here before it went out", number, got);
    at.on.must(from->question + 1 < heard.size() && heard[from->question + 1] == name,
               "Q{} got {}, of a question further back", number, got);
    at.on.must(std::ranges::find(paid, of) == paid.end(),
               "Q{} got {}, and it has cost a question already", number, got);
    paid.push_back(of);
  }
  task<void> person(int first) {
    for (int n = first; n < first + 6; ++n) {
      co_await at.sleep(up_to(500));
      if (!likely(how.leaves)) {
        co_await asks(n);
        continue;
      }
      const leaves one = begin(asks(n));
      co_await at.sleep(up_to(300));
      one.handle.destroy();
    }
  }
  task<void> labels() {
    for (int n = 0; n < 4; ++n) {
      co_await at.sleep(up_to(700));
      try {
        co_await at.port.write(at.on.loop, "label\r\n");
      } catch (const vtr::failure&) {
      }
    }
  }
  task<void> trouble() {
    for (int n = 0; n < 12; ++n) {
      co_await at.sleep(up_to(300));
      if (likely(how.noise))
        at.wire.arrives({0, serial::flaw::damaged});
      if (likely(how.busy))
        at.holds_the_loop(up_to(150));
      if (likely(how.restart)) {
        at.port.stop();
        at.port.start();
      }
      if (likely(how.still)) {
        at.wire.stands_still = true;
        co_await at.sleep(up_to(1'000));
        at.wire.goes_on();
      }
    }
  }
  task<void> all() {
    at.on.start("one", person(10));
    at.on.start("two", person(20));
    at.on.start("three", person(30));
    at.on.start("printer", labels());
    at.on.start("trouble", trouble());
    co_await at.sleep(seconds(1));
  }

  static constexpr std::int64_t patience_ms = 200;
  table at;
  habits how;
  std::vector<std::string> heard; // the questions, "17", in the order in which the device had them
  std::vector<sent_line> lines;   // all that it answered
  std::vector<std::string> paid;  // the questions whose late line went to another
  int ended = 0, answered = 0;
};

void each_answer_has_its_question(vtr::sim::test_bench& bench) {
  auto& dice = bench.dice();
  const auto some = [&dice](double most) { return dice.chance(0.5) ? most : 0.0; };
  const habits how{.late = some(0.2),
                   .silent = some(0.2),
                   .second_line = some(0.5),
                   .tail = some(0.5),
                   .noise = some(0.5),
                   .leaves = some(0.5),
                   .busy = some(0.5),
                   .restart = some(0.2),
                   .still = some(0.2)};
  bench.note("late {}, silent {}, second line {}, tail {}, noise {}", how.late, how.silent,
             how.second_line, how.tail, how.noise);
  bench.note("leaves {}, busy {}, restart {}, still {}", how.leaves, how.busy, how.restart,
             how.still);
  random_wire wire(bench, how);
  wire.at.run(wire.all());
}

// Where nothing goes wrong but what a real device does, each question has its answer.
void an_honest_device_answers_all(vtr::sim::test_bench& bench) {
  random_wire wire(bench, {.second_line = 0.5, .tail = 0.5});
  wire.at.run(wire.all());
  bench.must(wire.ended == 18, "every question ends: {}", wire.ended);
  bench.must(wire.answered == 18, "and has its answer: {}", wire.answered);
}

} // namespace

TEST_CASE("serial ask: whatever happens on the wire, an answer belongs to its question") {
  CHECK(vtr::sim::search(300, each_answer_has_its_question));
}

TEST_CASE("serial ask: a device that answers in time answers every question") {
  CHECK(vtr::sim::search(60, an_honest_device_answers_all));
}
