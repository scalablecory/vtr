// `usb_text`'s read_line() and read(): whole programs on the simulated Pico 2 that somebody types
// to. What is a line is usb_device_typing_test's; here it is who runs when, how the processor
// sleeps meanwhile, and what the terminal has of a program that no longer reads.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pico2/computer.hpp>
#include <vtr/pico2/testing/sim_pico.hpp>
#include <vtr/pico2/testing/sim_usb.hpp>
#include <vtr/testing/testing.hpp>

namespace pico = vtr::pico2;
using pico::testing::sim_computer;
using pico::testing::sim_pico;
using namespace vtr::time;

namespace {

using text_list =
    pico::basic_computer<sim_pico::chip_type, std::remove_const_t<decltype(pico::usb_text)>>;

struct slow_pico : sim_pico {
  slow_pico() { access_ns = 200; }
};

// Somebody opens a terminal, types this after `until`, and reads for so long.
struct person {
  std::string types{};
  duration until = milliseconds(300), reads = milliseconds(100);
  std::size_t packet = 1;
  std::string seen{};
  bool sent = false;
};
vtr::task<void> sit_down(sim_computer& it, person& who) {
  co_await it.wait(milliseconds(50));
  (void)co_await it.meet();
  (void)co_await it.open();
  who.seen = co_await it.read(who.until);
  who.sent = co_await it.type(who.types, who.packet);
  who.seen += co_await it.read(who.reads);
}

vtr::task<void> pause(vtr::exec::executor& time, duration length) {
  co_await time.sleep_for(length);
}

// The program of a lamp: it answers each line until "end".
vtr::task<void> answer_lines(auto& text, std::vector<std::string>& got) {
  for (;;) {
    const auto line = co_await text.read_line();
    got.emplace_back(line.view());
    if (line == "end")
      break;
    if (line == "lamp on")
      pico::say("the lamp is on");
    else
      pico::say("type lamp on");
  }
}

} // namespace

TEST_CASE("pico typing: a program answers each line, and the terminal shows both") {
  slow_pico board;
  person one{.types = "lamp on\rlamp\rend\r"};
  sim_computer pc(board.usb);
  pc.begin(sit_down(pc, one));
  text_list computer(board.chip(), pico::usb_text);
  auto [text] = computer.start();
  std::vector<std::string> got;
  computer.run(answer_lines(text, got));
  computer.run(pause(computer.time(), milliseconds(150)));
  CHECK(pc.ended());
  CHECK(one.sent);
  CHECK(got == (std::vector<std::string>{"lamp on", "lamp", "end"}));
  CHECK_EQ(one.seen, "\x01\x02lamp on\r\nthe lamp is on\r\nlamp\r\ntype lamp on\r\nend\r\n");
  CHECK_EQ(pc.wrong(), "");
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico typing: a program that waits for a line sleeps, also with a terminal open") {
  slow_pico board;
  // Longer than what is typed may wait for a busy program: this one is not busy, it sleeps.
  static_assert(vtr::usb_device::typing::patience < milliseconds(8000));
  person one{.types = "end\r", .until = milliseconds(8000)};
  sim_computer pc(board.usb);
  pc.begin(sit_down(pc, one));
  text_list computer(board.chip(), pico::usb_text);
  auto [text] = computer.start();
  std::vector<std::string> got;
  board.sleeps = 0;
  computer.run(answer_lines(text, got));
  CHECK(got == std::vector<std::string>{"end"});
  // Each millisecond of the computer's first half second, and hardly any after it.
  CHECK(board.sleeps < 1000);
  CHECK_EQ(board.faults(), 0u);
}

namespace {

// A line in two packets, the second of them at each moment of what the board does with the first.
struct moments {
  std::vector<duration> ended{}, given{}; // of each line: its Enter was taken, the program had it
};
vtr::task<void> type_in_two(sim_computer& it, const sim_pico& board, moments& of) {
  co_await it.wait(milliseconds(50));
  (void)co_await it.meet();
  (void)co_await it.open();
  (void)co_await it.read(milliseconds(300));
  for (unsigned n = 0; n < 300; ++n) {
    (void)co_await it.type("a");
    co_await it.wait(microseconds(n));
    (void)co_await it.type("\r");
    of.ended.push_back(board.now());
    co_await it.wait(milliseconds(3)); // nobody reads, so nothing else wakes the board
    (void)co_await it.read(microseconds(500));
    co_await it.wait(milliseconds(35)); // so few lines in a second are no question's cause
  }
}
vtr::task<void> note_lines(const sim_pico& board, auto& text, moments& of) {
  while (of.given.size() < 300) {
    (void)co_await text.read_line();
    of.given.push_back(board.now());
  }
}

} // namespace

TEST_CASE("pico typing: an Enter is heard at once, whatever the board does when it comes") {
  sim_pico board;
  board.access_ns = 1500; // a whole packet fits between two looks of the program
  moments of;
  sim_computer pc(board.usb);
  pc.begin(type_in_two(pc, board, of));
  text_list computer(board.chip(), pico::usb_text);
  auto [text] = computer.start();
  computer.run(note_lines(board, text, of));
  REQUIRE(of.given.size() == of.ended.size());
  duration longest{};
  for (std::size_t n = 0; n < of.given.size(); ++n)
    longest = std::max(longest, of.given[n] - of.ended[n]);
  CHECK(longest < milliseconds(1));
  CHECK_EQ(board.faults(), 0u);
}

namespace {

struct order {
  bool saying = false;
  unsigned within = 0; // lines given to the reader while another task was saying something
  unsigned lines = 0;
};
vtr::task<void> count_lines(auto& text, order& seen, vtr::io::cancel_token stop) {
  while (const auto line = co_await text.read_line(stop)) {
    ++seen.lines;
    seen.within += seen.saying ? 1 : 0;
  }
}
vtr::task<void> say_much(auto& computer, auto& text, order& seen) {
  vtr::exec::task_scope reader(computer.time());
  CHECK(reader.spawn(count_lines(text, seen, reader.token())));
  for (unsigned n = 0; n < 200; ++n) {
    seen.saying = true;
    for (unsigned k = 0; k < 20; ++k)
      pico::say("a line of about fifty characters, that somebody reads");
    seen.saying = false;
    co_await computer.time().sleep_for(milliseconds(10));
  }
  reader.cancel();
  co_await reader.join();
}

} // namespace

TEST_CASE("pico typing: a line that comes while a task says something is given after it") {
  slow_pico board;
  std::string many;
  for (unsigned n = 0; n < 50; ++n)
    many += "x\r";
  person one{.types = many, .reads = milliseconds(300), .packet = 2};
  sim_computer pc(board.usb);
  pc.begin(sit_down(pc, one));
  text_list computer(board.chip(), pico::usb_text);
  auto [text] = computer.start();
  order seen;
  computer.run(say_much(computer, text, seen));
  CHECK_EQ(seen.lines, 50u);
  CHECK_EQ(seen.within, 0u);
  CHECK_EQ(board.faults(), 0u);
}

namespace {

vtr::task<void> press_enter_to_start(auto& computer, auto& text, char& key, duration then) {
  key = co_await text.read();
  co_await computer.time().sleep_for(then);
}
vtr::task<void> type_twice(sim_computer& it, person& who, bool& rest) {
  co_await sit_down(it, who);
  rest = co_await it.type("yyy", 64, seconds(10));
}

} // namespace

TEST_CASE("pico typing: a program that read one key and plays on lets a terminal close") {
  slow_pico board;
  // More than the board has room for, so that the computer waits, as Linux does at close().
  person one{.types = "\r" + std::string(400, 'x'), .packet = 64};
  sim_computer pc(board.usb);
  bool rest = false;
  pc.begin(type_twice(pc, one, rest));
  text_list computer(board.chip(), pico::usb_text);
  auto [text] = computer.start();
  char key = '\0';
  computer.run(press_enter_to_start(computer, text, key, seconds(9)));
  CHECK_EQ(key, '\n');
  CHECK(!one.sent); // for some seconds it waits for the program
  CHECK(pc.ended());
  CHECK(rest);
  CHECK_EQ(board.faults(), 0u);
}

TEST_CASE("pico typing: after the end of the program what is typed makes no terminal wait") {
  slow_pico board;
  person one{.types = "end\r" + std::string(1000, 'x') + "\r", .packet = 64};
  sim_computer pc(board.usb);
  pc.begin(sit_down(pc, one));
  text_list computer(board.chip(), pico::usb_text);
  auto [text] = computer.start();
  std::vector<std::string> got;
  computer.run(answer_lines(text, got));
  board.end_program("", milliseconds(400));
  CHECK(pc.ended());
  CHECK(one.sent);
  CHECK_EQ(board.faults(), 0u);
}

namespace {

vtr::task<void> stop_after(vtr::exec::executor& time, duration much, vtr::io::cancel_source& end) {
  co_await time.sleep_for(much);
  end.request_cancel();
}
vtr::task<void> give_up_after(auto& computer, auto& text, duration patience, bool& nobody) {
  vtr::io::cancel_source stop;
  vtr::exec::task_scope clock(computer.time());
  CHECK(clock.spawn(stop_after(computer.time(), patience, stop)));
  const auto line = co_await text.read_line(stop.token());
  nobody = !line.has_value();
  co_await clock.join();
}

} // namespace

TEST_CASE("pico typing: a read with a token ends when it is asked to, on a charger too") {
  sim_pico board;
  text_list computer(board.chip(), pico::usb_text);
  auto [text] = computer.start();
  bool nobody = false;
  const std::int64_t before = board.now().ns;
  computer.run(give_up_after(computer, text, seconds(2), nobody));
  CHECK(nobody);
  CHECK(board.now().ns - before < seconds(2).ns + milliseconds(5).ns);
}

TEST_CASE("pico typing: a second computer object in one program hears nothing of the first") {
  std::vector<std::string> got;
  for (const char* typed : {"half", "end\r"}) {
    slow_pico board;
    person one{.types = typed};
    sim_computer pc(board.usb);
    pc.begin(sit_down(pc, one));
    text_list computer(board.chip(), pico::usb_text);
    auto [text] = computer.start();
    if (typed[0] == 'h') {
      bool nobody = false;
      computer.run(give_up_after(computer, text, seconds(1), nobody));
      CHECK(nobody);
    } else {
      computer.run(answer_lines(text, got));
    }
  }
  CHECK(got == std::vector<std::string>{"end"});
}

namespace {

vtr::task<void> read_compute_read(sim_pico& board, auto& text, std::vector<std::string>& got,
                                  bool says) {
  const auto first = co_await text.read_line();
  got.emplace_back(first.view());
  for (unsigned n = 0; n < 20; ++n) { // without a co_await
    board.compute(seconds(1));
    if (says)
      pico::say("busy");
  }
  co_await answer_lines(text, got);
}
vtr::task<void> compute_beside(auto& computer, sim_pico& board,
                               const std::vector<std::string>& got) {
  while (got.empty())
    co_await computer.time().sleep_for(milliseconds(1));
  for (unsigned n = 0; n < 20; ++n)
    board.compute(seconds(1));
}
vtr::task<void> read_beside(auto& computer, sim_pico& board, auto& text,
                            std::vector<std::string>& got) {
  vtr::exec::task_scope other(computer.time());
  CHECK(other.spawn(compute_beside(computer, board, got)));
  co_await answer_lines(text, got);
  co_await other.join();
}
vtr::task<void> type_and_wait(sim_computer& it, std::string& seen) {
  person one{.types = "go\r", .reads = milliseconds(20)};
  co_await sit_down(it, one);
  (void)co_await it.type("heater on\r", 1, seconds(30)); // most of it waits in the computer
  (void)co_await it.read(seconds(1));
  (void)co_await it.type("end\r", 1);
  seen = co_await it.read(milliseconds(50));
}

} // namespace

TEST_CASE("pico typing: what was typed while a program computed for long is not obeyed") {
  for (const bool says : {false, true}) {
    slow_pico board;
    std::string seen;
    sim_computer pc(board.usb);
    pc.begin(type_and_wait(pc, seen));
    text_list computer(board.chip(), pico::usb_text);
    auto [text] = computer.start();
    std::vector<std::string> got;
    computer.run(read_compute_read(board, text, got, says));
    CHECK(got == (std::vector<std::string>{"go", "end"}));
    computer.run(pause(computer.time(), milliseconds(100)));
    CHECK_EQ(seen, "end\r\n");
  }
}

TEST_CASE("pico typing: nor when another task computed while one waited for a line") {
  slow_pico board;
  std::string seen;
  sim_computer pc(board.usb);
  pc.begin(type_and_wait(pc, seen));
  text_list computer(board.chip(), pico::usb_text);
  auto [text] = computer.start();
  std::vector<std::string> got;
  computer.run(read_beside(computer, board, text, got));
  CHECK(got == (std::vector<std::string>{"go", "end"}));
}

namespace {

// A port of Linux with its echo on. From 400 ms to 600 ms nobody takes what the board says.
vtr::task<void> echo_with_a_pause(sim_computer& it, std::string& seen, unsigned& sent) {
  co_await it.wait(milliseconds(50));
  (void)co_await it.meet();
  (void)co_await it.open();
  seen = co_await it.read(milliseconds(300));
  co_await it.wait(milliseconds(300));
  for (unsigned n = 0; n < 1500; ++n) {
    const std::string got = co_await it.read(milliseconds(1));
    std::string back;
    for (const char c : got) {
      if (c == '\r' || c == '\n') {
        back += "\r\n";
      } else if (static_cast<unsigned char>(c) < ' ') {
        back += '^';
        back += static_cast<char>(c ^ 0x40);
      } else {
        back += c;
      }
    }
    seen += got;
    if (!back.empty()) {
      (void)co_await it.type(back);
      sent += static_cast<unsigned>(back.size());
    }
  }
}
vtr::task<void> say_then_answer(auto& computer, auto& text, std::vector<std::string>& got) {
  co_await computer.time().sleep_for(milliseconds(500));
  pico::say("Type lamp on");
  pico::say("lamp on");
  co_await computer.time().sleep_for(milliseconds(100));
  vtr::exec::task_scope reader(computer.time());
  vtr::io::cancel_source stop;
  CHECK(reader.spawn(stop_after(computer.time(), seconds(3), stop)));
  while (const auto line = co_await text.read_line(stop.token())) {
    got.emplace_back(line->view());
    pico::say("the lamp is on");
  }
  co_await reader.join();
}

} // namespace

TEST_CASE("pico typing: a program that first reads in a pause of an echoing port hears nothing") {
  slow_pico board;
  std::string seen;
  unsigned sent = 0;
  sim_computer pc(board.usb);
  pc.begin(echo_with_a_pause(pc, seen, sent));
  text_list computer(board.chip(), pico::usb_text);
  auto [text] = computer.start();
  std::vector<std::string> got;
  computer.run(say_then_answer(computer, text, got));
  CHECK(got.empty());
  CHECK(seen.contains("[this port sends back what the board says"));
  CHECK(sent < 300); // each of its words once
  CHECK_EQ(board.faults(), 0u);
}

namespace {

vtr::task<void> type_on(sim_computer& it, person& who, person& then) {
  co_await sit_down(it, who);
  then.sent = co_await it.type(then.types, 64);
  then.seen = co_await it.read(milliseconds(100));
}

} // namespace

TEST_CASE("pico typing: a panic while a task reads makes no terminal wait") {
  slow_pico board;
  person one{.types = "lam", .reads = milliseconds(20)};
  person after{.types = "p on\r" + std::string(1000, 'x') + "\r"};
  sim_computer pc(board.usb);
  pc.begin(type_on(pc, one, after));
  text_list computer(board.chip(), pico::usb_text);
  auto [text] = computer.start();
  std::vector<std::string> got;
  auto reader = answer_lines(text, got);
  reader.handle().resume();
  computer.run(pause(computer.time(), milliseconds(380)));
  board.end_program("it is over\n", milliseconds(600)); // the reader is not resumed any more
  CHECK(pc.ended());
  CHECK(after.sent);
  CHECK(got.empty());
  CHECK((one.seen + after.seen).contains("it is over\r\n"));
  CHECK_EQ(board.faults(), 0u);
}

namespace {

vtr::task<void> clear_a_halt(sim_computer& it, std::string& seen) {
  person one{.types = "go\r", .reads = milliseconds(20)};
  co_await sit_down(it, one);
  (void)co_await it.type("lamp", 64); // it waits in the controller
  co_await it.wait(milliseconds(5));
  (void)co_await it.control(vtr::usb::clear_halt(0x02));
  (void)co_await it.type(" on\rend\r", 1, seconds(2));
  seen = co_await it.read(milliseconds(50));
}
vtr::task<void> read_wait_read(auto& computer, auto& text, std::vector<std::string>& got) {
  const auto first = co_await text.read_line();
  got.emplace_back(first.view());
  co_await computer.time().sleep_for(milliseconds(500));
  co_await answer_lines(text, got);
}

} // namespace

TEST_CASE("pico typing: a halt that is cleared while something waits loses nothing of it") {
  slow_pico board;
  std::string seen;
  sim_computer pc(board.usb);
  pc.begin(clear_a_halt(pc, seen));
  text_list computer(board.chip(), pico::usb_text);
  auto [text] = computer.start();
  std::vector<std::string> got;
  computer.run(read_wait_read(computer, text, got));
  CHECK(got == (std::vector<std::string>{"go", "lamp on", "end"}));
  CHECK_EQ(pc.wrong(), "");
  CHECK_EQ(board.faults(), 0u);
}
