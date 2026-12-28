// `usb_text`: whole programs on the simulated Pico 2, with a computer at the USB cable. Who reads
// when, what is kept, how long `say` may hold the core, and what is said after the program's end
// and after the watchdog's restart.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <span>
#include <string>
#include <type_traits>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/i2s/stream.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pico2/computer.hpp>
#include <vtr/pico2/last_words.hpp>
#include <vtr/pico2/panic_lamp.hpp>
#include <vtr/pico2/testing/sim_pico.hpp>
#include <vtr/pico2/testing/sim_usb.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace pico = vtr::pico2;
using pico::testing::sim_computer;
using pico::testing::sim_pico;
using namespace vtr::time;

namespace {

using text_list =
    pico::basic_computer<sim_pico::chip_type, std::remove_const_t<decltype(pico::usb_text)>>;

// A board whose program is slow, for a quick test: the start asks the time for 10 ms.
struct slow_pico : sim_pico {
  slow_pico() { access_ns = 200; }
};

vtr::task<void> say_each(vtr::exec::executor& time, unsigned lines, duration pause) {
  for (unsigned n = 0; n < lines; ++n) {
    pico::say(("line " + std::to_string(n)).c_str());
    co_await time.sleep_for(pause);
  }
}
vtr::task<void> pause(vtr::exec::executor& time, duration length) {
  co_await time.sleep_for(length);
}
std::string lines_until(unsigned end) {
  std::string all;
  for (unsigned n = 0; n < end; ++n)
    all += "line " + std::to_string(n) + "\r\n";
  return all;
}

// Somebody at the computer: the board is plugged in after `before`, a terminal is opened `until`
// later, and reads for so long.
struct visit {
  duration before = milliseconds(50), until{}, reads = milliseconds(300);
  duration again = microseconds(250);
  bool met = false, opened = false;
  std::string seen{};
};
vtr::task<void> come(sim_computer& it, visit& mine) {
  co_await it.wait(mine.before);
  mine.met = co_await it.meet();
  co_await it.wait(mine.until);
  mine.opened = co_await it.open();
  mine.seen = co_await it.read(mine.reads, mine.again);
}

} // namespace

TEST_CASE("pico usb: a computer meets the board, and its terminal shows each line") {
  slow_pico board;
  visit one{.before = milliseconds(100), .reads = milliseconds(900)};
  sim_computer pc(board.usb);
  pc.begin(come(pc, one));
  text_list computer(board.chip(), pico::usb_text);
  auto [text] = computer.start();
  CHECK(!text.heard());
  computer.run(say_each(computer.time(), 20, milliseconds(50)));
  CHECK(one.met);
  CHECK(one.opened);
  CHECK(text.heard());
  computer.run(pause(computer.time(), milliseconds(400)));
  CHECK(pc.ended());
  CHECK_EQ(one.seen, lines_until(20));
  CHECK_EQ(pc.wrong(), "");
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico usb: on a charger the program runs as if the cable were not there") {
  sim_pico board;
  text_list computer(board.chip(), pico::usb_text);
  auto [text] = computer.start();
  std::int64_t longest = 0;
  for (unsigned n = 0; n < 500; ++n) {
    const std::int64_t before = board.now().ns;
    pico::say("a line of about fifty characters, that nobody reads");
    longest = std::max(longest, board.now().ns - before);
  }
  CHECK(longest < microseconds(20).ns);
  CHECK(!text.heard());
  board.sleeps = 0;
  computer.run(pause(computer.time(), seconds(5)));
  CHECK(board.sleeps <= 3);
  CHECK_EQ(board.faults(), 0u);
}

namespace {

vtr::task<void> come_late_and_again(sim_computer& it, visit& first, visit& second) {
  co_await come(it, first);
  (void)co_await it.close();
  co_await it.wait(milliseconds(500));
  second.opened = co_await it.open();
  second.seen = co_await it.read(second.reads);
}

} // namespace

TEST_CASE("pico usb: who opens a terminal late gets the last of it, and how much is gone") {
  slow_pico board;
  visit first{.until = milliseconds(800)}, second;
  sim_computer pc(board.usb);
  pc.begin(come_late_and_again(pc, first, second));
  text_list computer(board.chip(), pico::usb_text);
  (void)computer.start();
  computer.run(say_each(computer.time(), 300, milliseconds(1)));
  computer.run(pause(computer.time(), milliseconds(1000)));
  pico::say("while it was closed");
  computer.run(pause(computer.time(), milliseconds(900)));
  CHECK(pc.ended());
  const std::size_t note = first.seen.find("characters are missing here]\r\n");
  REQUIRE(note != std::string::npos);
  CHECK(first.seen.starts_with("["));
  const std::string kept = first.seen.substr(first.seen.find('\n') + 1);
  CHECK(kept.size() > 1000 && kept.size() <= 1024);
  CHECK(lines_until(300).ends_with(kept));
  CHECK_EQ(second.seen, "while it was closed\r\n");
  CHECK_EQ(pc.wrong(), "");
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico usb: the lines of a program that never waits come out as they are said") {
  slow_pico board;
  visit one{.reads = milliseconds(300)};
  sim_computer pc(board.usb);
  pc.begin(come(pc, one));
  text_list computer(board.chip(), pico::usb_text);
  auto [text] = computer.start();
  computer.run(pause(computer.time(), milliseconds(250)));
  REQUIRE(text.heard());
  for (unsigned n = 0; n < 20; ++n) {
    pico::say(("line " + std::to_string(n)).c_str());
    board.compute(milliseconds(20));
  }
  CHECK(pc.ended());
  CHECK(one.seen.starts_with("line 0\r\nline 1\r\n"));
  CHECK_EQ(board.faults(), 0u);
}

// The terminal is open and its program does not read: Ctrl-S, or a window that is being moved.
TEST_CASE("pico usb: a reader who stops costs 2 ms at once and a fifth of the time") {
  slow_pico board;
  visit one{.reads = milliseconds(200)};
  sim_computer pc(board.usb);
  pc.begin(come(pc, one));
  text_list computer(board.chip(), pico::usb_text);
  auto [text] = computer.start();
  computer.run(pause(computer.time(), milliseconds(400)));
  REQUIRE(text.heard());
  const std::string line(49, 'x');
  std::int64_t longest = 0, held = 0;
  const std::int64_t begun = board.now().ns;
  // After 50 ms the reader counts as gone, and nothing is held for it.
  while (board.now().ns - begun < milliseconds(45).ns) {
    const std::int64_t before = board.now().ns;
    pico::say(line.c_str());
    longest = std::max(longest, board.now().ns - before);
    held += board.now().ns - before;
    computer.run(pause(computer.time(), microseconds(500)));
  }
  CHECK(longest > microseconds(1900).ns); // it did wait
  CHECK(longest < microseconds(2100).ns);
  CHECK(text.heard());
  CHECK(held < milliseconds(45 / 5 + 2 + 2).ns); // the share, the first hold, the calls
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico usb: a reader who is there loses nothing of a long text said at once") {
  slow_pico board;
  visit one{.reads = milliseconds(300), .again = microseconds(5)};
  sim_computer pc(board.usb);
  pc.begin(come(pc, one));
  text_list computer(board.chip(), pico::usb_text);
  (void)computer.start();
  computer.run(pause(computer.time(), milliseconds(250)));
  std::string all;
  for (unsigned n = 0; n < 40; ++n) {
    const std::string line = std::to_string(n) + std::string(46, '.');
    pico::say(line.c_str());
    all += line + "\r\n";
  }
  CHECK(all.size() > 1900);
  computer.run(pause(computer.time(), milliseconds(300)));
  CHECK(pc.ended());
  CHECK_EQ(one.seen, all);
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico usb: a program that has ended is still heard, by who opens a terminal later") {
  slow_pico board;
  visit one{.before = milliseconds(500)};
  sim_computer pc(board.usb);
  pc.begin(come(pc, one));
  text_list computer(board.chip(), pico::usb_text);
  (void)computer.start();
  pico::say("up");
  board.end_program("panic: too warm", milliseconds(1200));
  CHECK(pc.ended());
  CHECK_EQ(one.seen, "up\r\npanic: too warm\r\n");
  CHECK_EQ(pc.wrong(), "");
  CHECK_EQ(board.faults(), 0u);
}

namespace {

// With `before`, a terminal is open from the start, and that is what it shows.
vtr::task<void> stay_over_a_restart(sim_computer& it, sim_pico& board, bool& left,
                                    std::string& seen, std::string* before = nullptr) {
  co_await it.wait(milliseconds(50));
  (void)co_await it.meet();
  if (before != nullptr) {
    (void)co_await it.open();
    *before = co_await it.read(milliseconds(300));
  }
  while (board.usb.model.attached())
    co_await it.wait(milliseconds(1));
  left = true;
  while (!board.usb.model.attached())
    co_await it.wait(milliseconds(1));
  (void)co_await it.meet();
  (void)co_await it.open();
  seen = co_await it.read(milliseconds(300));
}

} // namespace

TEST_CASE("pico usb: the program after the watchdog's restart first says why the last one ended") {
  slow_pico board;
  std::string seen;
  bool left = false;
  sim_computer pc(board.usb);
  pc.begin(stay_over_a_restart(pc, board, left, seen));
  {
    text_list computer(board.chip(), pico::usb_text);
    (void)computer.start();
    pico::say("up");
    board.end_program("panic: too warm\n  at main.cpp:7", milliseconds(100));
    CHECK(board.words.kept());
    CHECK(board.ending != nullptr);
  }
  CHECK(board.ending == nullptr);    // the part is gone, and nobody asks it any more
  for (unsigned n = 0; n < 2; ++n) { // the second restart comes after somebody has read them
    board.restart_by_watchdog();
    text_list computer(board.chip(), pico::usb_text);
    (void)computer.start();
    pico::say("up again");
    computer.run(pause(computer.time(), milliseconds(1000)));
    CHECK(!board.words.kept());
  }
  CHECK(left);
  CHECK(pc.ended());
  CHECK_EQ(seen, "[said before the board started anew:]\r\npanic: too warm\r\n  at main.cpp:7\r\n"
                 "up again\r\n");
  CHECK_EQ(pc.wrong(), "");
}

TEST_CASE("pico usb: who watched the panic finds it again in the terminal after the restart") {
  slow_pico board;
  std::string before, seen;
  bool left = false;
  sim_computer pc(board.usb);
  pc.begin(stay_over_a_restart(pc, board, left, seen, &before));
  {
    text_list computer(board.chip(), pico::usb_text);
    (void)computer.start();
    pico::say("up");
    computer.run(pause(computer.time(), milliseconds(250)));
    board.end_program("panic: too warm", milliseconds(500));
  }
  board.restart_by_watchdog();
  text_list computer(board.chip(), pico::usb_text);
  (void)computer.start();
  computer.run(pause(computer.time(), milliseconds(1000)));
  CHECK(pc.ended());
  CHECK_EQ(before, "up\r\npanic: too warm\r\n");
  CHECK_EQ(seen, "[said before the board started anew:]\r\npanic: too warm\r\n");
  CHECK(!board.words.kept());
  CHECK_EQ(pc.wrong(), "");
}

TEST_CASE("pico usb: a cause read only after a second end is told once more by the next program") {
  const std::string cause = "[said before the board started anew:]\r\npanic: the cause\r\n";
  slow_pico board;
  board.words.begin(board.build);
  board.words.add("panic: the cause\n");
  std::string before, seen;
  bool left = false;
  sim_computer pc(board.usb);
  pc.begin(stay_over_a_restart(pc, board, left, seen, &before));
  {
    text_list computer(board.chip(), pico::usb_text);
    (void)computer.start();
    board.end_program("panic: what came of it", milliseconds(700));
  }
  board.restart_by_watchdog();
  text_list computer(board.chip(), pico::usb_text);
  (void)computer.start();
  computer.run(pause(computer.time(), milliseconds(1000)));
  CHECK(pc.ended());
  CHECK_EQ(before, cause + "panic: what came of it\r\n");
  CHECK_EQ(seen, cause);
}

namespace {

// What a computer is shown that comes after the last of these programs: each says its words, ends
// and is started anew, and the last one runs.
struct one_program {
  std::uint32_t build;
  const char* last_words;
};
std::string seen_after(std::initializer_list<one_program> ends, std::uint32_t last_build) {
  slow_pico board;
  for (const one_program& it : ends) {
    board.build = it.build;
    {
      text_list computer(board.chip(), pico::usb_text);
      (void)computer.start();
      board.end_program(it.last_words, milliseconds(20));
    }
    board.restart_by_watchdog();
  }
  board.build = last_build;
  visit one;
  sim_computer pc(board.usb);
  pc.begin(come(pc, one));
  text_list computer(board.chip(), pico::usb_text);
  (void)computer.start();
  computer.run(pause(computer.time(), milliseconds(800)));
  CHECK(pc.ended());
  CHECK_EQ(board.faults(), 0u);
  return one.seen;
}

} // namespace

TEST_CASE("pico usb: of several ends that nobody has read, the first is told") {
  CHECK_EQ(seen_after({{1, "panic: the cause"}, {1, "panic: what came of it"}}, 1),
           "[said before the board started anew:]\r\npanic: the cause\r\n");
}

TEST_CASE("pico usb: the words of another build are told as another program's") {
  CHECK_EQ(seen_after({{1, "panic: of the old one"}}, 2),
           "[said by a program here before this:]\r\npanic: of the old one\r\n");
  // Its own end is of more use to it.
  CHECK_EQ(seen_after({{1, "panic: of the old one"}, {2, "panic: of the new one"}}, 2),
           "[said before the board started anew:]\r\npanic: of the new one\r\n");
}

TEST_CASE("pico usb: a program whose own end replaces another's words says each once") {
  slow_pico board;
  board.words.begin(1);
  board.words.add("panic: of the old one\n");
  board.build = 2;
  visit one;
  sim_computer pc(board.usb);
  pc.begin(come(pc, one));
  text_list computer(board.chip(), pico::usb_text);
  (void)computer.start();
  board.end_program("panic: of the new one", milliseconds(600));
  CHECK(pc.ended());
  CHECK_EQ(one.seen, "panic: of the new one\r\n");
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico usb: a timer that stops while somebody reads does not hold the program") {
  slow_pico board;
  visit one{.reads = milliseconds(100)};
  sim_computer pc(board.usb);
  pc.begin(come(pc, one));
  text_list computer(board.chip(), pico::usb_text);
  auto [text] = computer.start();
  computer.run(pause(computer.time(), milliseconds(400)));
  REQUIRE(text.heard());
  board.ticks.timer0.dead = true; // the crystal has died
  board.at(seconds(5), [] { vtr::panic("say holds the core for ever"); });
  const std::int64_t begun = board.now().ns;
  for (unsigned n = 0; n < 60; ++n)
    pico::say("a line of about fifty characters, that nobody reads");
  CHECK(board.now().ns - begun < seconds(1).ns);
}

namespace {

vtr::task<void> see_the_panic(sim_computer& it, sim_pico& board) {
  visit one{.before = milliseconds(30), .reads = milliseconds(150)};
  co_await come(it, one);
  const bool good = one.seen == "up\r\npanic: too warm\r\n" && it.wrong().empty() &&
                    board.pins.transitions(pico::led_pin) != 0 && board.faults() == 0;
  std::_Exit(good ? 0 : 1);
}

} // namespace

TEST_CASE("pico usb: a computer meets a board whose lamp shows a panic, and reads why") {
  CHECK(vtr::testing::holds_in_child(
      [] {
        static slow_pico board;
        static sim_computer pc(board.usb);
        pc.begin(see_the_panic(pc, board));
        static text_list computer(board.chip(), pico::usb_text);
        (void)computer.start();
        pico::say("up");
        board.ending->over();
        pico::say("panic: too warm");
        pico::show_panic(board.chip(), [] {
          board.compute(microseconds(20)); // the lamp's loop itself takes no simulated time
          board.ending->serve();
        });
        return false;
      },
      20));
}

TEST_CASE("pico usb: memory that holds anything after power-on is not taken for last words") {
  pico::last_words words;
  std::memset(&words, 0xff, sizeof(words));
  CHECK(!words.kept());
  std::memset(&words, 0, sizeof(words));
  CHECK(!words.kept());
  words.begin(7);
  words.add("why\n");
  REQUIRE(words.kept());
  CHECK(words.view().ends_with(":]\r\nwhy\r\n"));
  words.text[words.size - 3] ^= 1;
  CHECK(!words.kept());
  words.text[words.size - 3] ^= 1;
  CHECK(words.kept());
  words.size += 1;
  CHECK(!words.kept());
  words.size = 1'000'000;
  CHECK(!words.kept());
  words.begin(7);
  CHECK(words.kept());
  words.who = 8;
  CHECK(!words.kept());
  words.who = 7;
  words.forget();
  CHECK(!words.kept());
}

TEST_CASE("pico usb: last words that are too long keep their beginning, and a mark at the cut") {
  constexpr std::size_t head = 39, whole = 493 - head; // of 500, 7 are for the mark
  // Said at once, and one character after the other.
  for (const bool by_one : {false, true}) {
    const auto kept = [&](const std::string& text) {
      // As the processor's memory has it: nothing may be written behind it.
      const auto words = std::make_unique<pico::last_words>();
      words->begin(7);
      if (!by_one)
        words->add(text);
      for (std::size_t n = 0; by_one && n < text.size(); ++n) {
        words->add(text.substr(n, 1));
        CHECK(words->kept());
      }
      CHECK(words->kept());
      CHECK(words->size <= 500);
      return std::string(words->view().substr(head));
    };
    const std::string x(whole, 'x');
    CHECK_EQ(kept(x), x);
    CHECK_EQ(kept(x + "x"), x + "[...]\r\n");
    CHECK_EQ(kept(x + "\n"), x + "[...]\r\n");
    CHECK_EQ(kept(x + std::string(2000, 'y') + "\n"), x + "[...]\r\n");
    CHECK_EQ(kept(x.substr(2) + "\n"), x.substr(2) + "\r\n");
    CHECK_EQ(kept(x.substr(1) + "\nmore"), x.substr(1) + "[...]\r\n");
  }
}

TEST_CASE("pico usb: a start that failed is told once a later one works") {
  slow_pico board;
  visit one{.before = milliseconds(200)};
  sim_computer pc(board.usb);
  pc.begin(come(pc, one));
  pico::basic_computer computer(board.chip(), pico::usb_text, pico::watchdog);
  board.ticks.watchdog.dead = true;
  try {
    (void)computer.start();
    CHECK(false);
  } catch (const vtr::io_failure&) {
    pico::say("it did not start: once more");
  }
  board.ticks.watchdog.dead = false;
  (void)computer.start();
  pico::say("up");
  computer.run(pause(computer.time(), milliseconds(900)));
  CHECK(pc.ended());
  CHECK_EQ(one.seen, "it did not start: once more\r\nup\r\n");
  CHECK_EQ(board.faults(), 0u);
}

namespace {

vtr::task<void> only_meet(sim_computer& it, bool& met) {
  co_await it.wait(milliseconds(100));
  met = co_await it.meet();
}

} // namespace

TEST_CASE("pico usb: a computer meets a program that computes for 20 ms at a time") {
  slow_pico board;
  bool met = false;
  sim_computer pc(board.usb);
  pc.begin(only_meet(pc, met));
  text_list computer(board.chip(), pico::usb_text);
  (void)computer.start();
  for (unsigned n = 0; n < 60 && !pc.ended(); ++n) {
    board.compute(milliseconds(20));
    computer.run(pause(computer.time(), microseconds(100)));
  }
  CHECK(pc.ended());
  CHECK(met);
  CHECK_EQ(pc.wrong(), "");
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico usb: the computer sees the board leave at each start, and the program's own name") {
  static constexpr vtr::usb_device::identity mine{
      .vendor = 0x1234, .product = 0x5678, .maker = "me", .name = "my lamp"};
  slow_pico board;
  board.usb.model.hold_in_reset(true);
  pico::basic_computer computer(board.chip(), pico::usb_text_as<mine>);
  (void)computer.start();
  CHECK(board.usb.model.attached());
  CHECK(board.now().ns >= milliseconds(10).ns);
  bool met = false;
  sim_computer pc(board.usb);
  pc.begin(only_meet(pc, met));
  computer.run(pause(computer.time(), milliseconds(400)));
  CHECK(met);
  REQUIRE(pc.about.size() == 18);
  const std::array<std::byte, 4> number{std::byte{0x34}, std::byte{0x12}, std::byte{0x78},
                                        std::byte{0x56}};
  CHECK(std::ranges::equal(std::span(pc.about).subspan(8, 4), number));
  CHECK_EQ(board.faults(), 0u);
}

namespace {

constexpr auto speaker = pico::i2s_out<20, 18>;

// A sound of `blocks` halves of the memory, and a line of text for each millisecond of it.
vtr::task<void> play_and_say(auto& sound, std::span<std::byte> memory, unsigned blocks) {
  vtr::io::cancel_source end;
  unsigned made = 0;
  (void)co_await vtr::i2s::play(
      sound, memory,
      [&](vtr::i2s::frames block) {
        for (vtr::i2s::stereo& frame : block)
          frame = {1 << 20, 1 << 20};
        // Not in the first halves: they are made before the sound plays, when nothing is late.
        for (unsigned n = 0; made >= 3 && n < 30; ++n)
          pico::say("a line of fifty characters that the reader does not take");
        if (++made == blocks)
          end.request_cancel();
      },
      end.token());
}
vtr::task<void> say_and_restart(vtr::exec::executor& time, auto& dog, unsigned lines) {
  for (unsigned n = 0; n < lines; ++n) {
    dog.start(milliseconds(20));
    for (unsigned k = 0; k < 20; ++k)
      pico::say("a line of fifty characters that the reader does not take");
    co_await time.sleep_for(milliseconds(5));
  }
}

} // namespace

TEST_CASE("pico usb: a reader who stops makes no gap in a sound, and wakes no watchdog") {
  static std::array<std::byte, vtr::i2s::bytes_for(milliseconds(20), speaker.form)> memory;
  slow_pico board;
  board.sound.connect(20, 18);
  visit one{.reads = milliseconds(150)};
  sim_computer pc(board.usb);
  pc.begin(come(pc, one));
  pico::basic_computer computer(board.chip(), pico::usb_text, speaker, pico::watchdog);
  auto [text, sound, dog] = computer.start();
  computer.run(pause(computer.time(), milliseconds(350)));
  REQUIRE(text.heard());
  computer.run(play_and_say(sound, memory, 12));
  CHECK_EQ(sound.gaps(), 0u);
  computer.run(say_and_restart(computer.time(), dog, 40));
  dog.stop();
  CHECK(!board.dog.ended);
  CHECK_EQ(board.faults(), 0u);
}
