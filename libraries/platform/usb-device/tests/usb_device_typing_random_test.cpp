// usb_device::typing in random worlds: ports that open, open again, close, are reset, stall and
// echo; a program that says things, reads, stops reading, and computes with and without polling.
// A model knows of each byte that the device took who sent it, and holds the board to this:
//   - every line that the program gets is one that somebody typed, from its first character to its
//     last, in the order in which they were typed, and none twice;
//   - so none of the board's own words, which a port with its echo on sends back, is ever one;
//   - of each loss the terminal was told before the program got a later line, but for what came
//     through a port that closed before the first read, or that sent back what it got and closed;
//   - a line is lost for one of these causes alone: it is longer than 80 characters; the program
//     had not read for five seconds, or not yet; its port sends back what it gets, or did since it
//     was opened; the port was open before the first read, and closed before it had answered the
//     question, or sent more than 64 characters before that; it closed, and a line ends as the
//     board's do; the bus was reset; more was said than the board keeps (said_too_much()); and
//     where none of them was, the terminal is told of no loss;
//   - after a new opening without an echo, a line is heard.
// What the model forgives: an echo later than 60 ms after the port has read the text (typing.hpp
// says what a later one can do), a last line without an end, and an echo that comes on in the
// middle of what somebody types: the letters and the Enter of the line that is on its way come
// double, but never with other words of the board. Once more, and not a third time, may come: a
// line that somebody typed, when it has less than eight characters; and what was shown of a paste
// whose lines end with CR LF, when it is longer than what is kept.
#include <algorithm>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb_device/typing.hpp>

#include "usb_device_bench.hpp"

using namespace usb_device_tests;
using vtr::usb_device::typing;

namespace {

// What the program and the terminal got from the reader, in this order: a line, or a notice.
struct entry {
  bool given;
  std::string what;
};

// The text as typing.hpp sees it, with a note of each notice.
struct noted_text {
  using serial = vtr::usb_device::serial<256>;
  serial& to;
  std::vector<entry>& log;
  static constexpr std::string_view question = serial::question;
  static constexpr std::size_t kept = serial::kept, long_enough = serial::long_enough;
  [[nodiscard]] auto far() const { return to.far(); }
  [[nodiscard]] bool said_since(std::uint32_t from) const { return to.said_since(from); }
  [[nodiscard]] auto said(std::uint32_t from, std::string_view heard, bool ended, bool anew) const {
    return to.said(from, heard, ended, anew);
  }
  void end_shown() { to.end_shown(); }
  void add(std::string_view text) {
    if (text.starts_with("[") && text.size() > 1)
      log.push_back({false, std::string(text)});
    to.add(text);
  }
  [[nodiscard]] vtr::time::instant now() const { return to.now(); }
  [[nodiscard]] bool heard() const { return to.heard(); }
  [[nodiscard]] std::size_t room() const { return to.room(); }
  [[nodiscard]] bool asleep() const { return to.asleep(); }
  auto hear_with(vtr::usb_device::detail::listener& typed) { return to.hear_with(typed); }
};

struct world : bench {
  typing keys{};
  std::vector<entry> log{};
  noted_text noted{text, log};

  // --- the program ---------------------------------------------------------------------------
  std::optional<vtr::io::cancel_source> stop{};
  vtr::task<void> program{};
  std::coroutine_handle<> computes{};     // the program, while it computes and does not read
  unsigned compute_after_line = 0;        // ms, once, without a look at what is typed
  bool says_meanwhile = false;            // then the device is polled, and the reader is not
  std::optional<std::uint64_t> read_at{}; // when it read last
  bool served_a_read = false;             // the device was polled since the first read began
  [[nodiscard]] bool reads_now() const {
    return program.valid() && !program.done() && computes == nullptr;
  }

  // --- the computer --------------------------------------------------------------------------
  struct byte {
    std::uint64_t due;
    char what;
    bool typed;
    bool may_go = false; // there is a cause to lose it
    bool enter = false;  // the echo of the Enter behind a line whose letters had none
  };
  std::deque<byte> out{}; // what it has not brought to the device
  // What it has read of a line without an echo, before the line's end: something that was typed, or
  // the board's own.
  enum class shown : std::uint8_t { nothing, typed, boards } silently = shown::nothing;
  bool open = false, echoes = false;
  bool echoed = false; // since the port was opened, it did
  // The program's first read found the port open, and the question is not answered yet.
  bool asks_late = false;
  std::size_t late_bytes = 0; // that came since then
  std::uint64_t asked_until = ~std::uint64_t{0};
  bool was_away = false; // the program, for too long
  std::uint64_t away_at = 0, arrived_at = 0, quiet_from = 0;
  bool caused = false; // there was a cause to lose anything, once
  unsigned lag = 0;    // ms
  std::size_t packet = 64;
  // The line that the device has got so far, and those that it has.
  struct line {
    std::string what;
    bool typed; // each character of it
    bool may_go = false;
    bool some_typed = false;
    bool again = false;      // may_come_again()
    bool untellable = false; // its port sent back what it got, and is closed
  };
  line so_far{"", true};
  std::vector<line> came{};
  void cause() { // to lose all that is on its way
    caused = true;
    for (byte& one : out)
      one.may_go = true;
    for (line& one : came)
      one.may_go = true;
    so_far.may_go = true;
  }
  void look_for_causes() {
    // What the computer held back when the program was away too long is as old, up to a pause,
    // which begins when the program is back.
    was_away = was_away && cable.now() - std::max(arrived_at, away_at) < 60 * ticks_per_ms;
    if (reads_now()) {
      if (!read_at && open) {
        asks_late = true;
        late_bytes = 0;
        much_since = much_since || text.far().at != 0; // when that went out, nobody has noted
      }
      read_at = cable.now();
    } else if (!read_at || cable.now() - *read_at > 4900 * ticks_per_ms) {
      was_away = true;
      away_at = cable.now();
    }
    if (was_away)
      cause();
    if (reads_now() && out.empty()) // it holds nothing back
      was_away = false;
    // Without a read the device leaves in the computer what may hide the answer.
    if (!reads_now())
      quiet_from = cable.now();
    quiet_from = std::max(quiet_from, arrived_at);
    if (cable.now() > asked_until && cable.now() - quiet_from > 25 * ticks_per_ms) {
      asks_late = false;
      asked_until = ~std::uint64_t{0};
    }
    if (echoed || (asks_late && late_bytes > 64) || said_too_much())
      cause();
  }
  // Whether more text may come back, or is still to go out, than the board keeps: then it cannot
  // compare what comes with it. What the computer has read is forgotten after two spans of 250 ms
  // in each of which the program read, and nothing came or waited in the reader for the answer to a
  // question, 100 ms and a pause; and so is that it was too much.
  std::uint32_t read_before = 0, read_since = 0; // the span before this one, and this one
  bool much_before = false, much_since = false;
  std::uint64_t span_from = 0;
  bool crlf = false; // the terminal's lines end as the board's do
  [[nodiscard]] bool said_too_much() {
    const auto far = text.far();
    const std::uint64_t still_from = std::max({arrived_at, quiet_from, span_from});
    if (cable.now() - still_from > 390 * ticks_per_ms) {
      read_before = std::exchange(read_since, far.at);
      much_before = std::exchange(much_since, false);
      span_from = cable.now();
    }
    much_since = much_since || far.end - read_before > noted_text::kept;
    return much_before || much_since;
  }
  // Whether the line that has just come is the first echo of a line that somebody typed, and may be
  // given.
  [[nodiscard]] bool may_come_again() const {
    const std::string& what = so_far.what;
    if (so_far.some_typed || what.empty())
      return false;
    bool typed = false;
    for (const line& one : came) {
      if (one.again && one.what == what)
        return false;
      typed = typed || (one.typed && one.what.contains(what));
    }
    if (typed && what.size() < noted_text::long_enough)
      return true;
    // What waits in the reader before it is shown before it is looked at.
    constexpr std::uint32_t waits_there = 144;
    const bool too_long =
        much_before || much_since || text.far().end + waits_there - read_before > noted_text::kept;
    return typed && crlf && too_long;
  }

  std::uint32_t state;
  explicit world(std::uint32_t seed) : state(seed * 2'654'435'769u + 1) {
    also = [this] {
      if (computes != nullptr)
        return;
      served_a_read = served_a_read || reads_now();
      if (keys.serve(noted, chip))
        device.poll();
      (void)keys.resume();
    };
  }
  ~world() { program = {}; }
  std::uint32_t random(std::uint32_t below) {
    state = state * 1'664'525u + 1'013'904'223u;
    return (state >> 8) % below;
  }

  struct pause {
    world* of;
    [[nodiscard]] bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> who) const noexcept { of->computes = who; }
    void await_resume() const noexcept {}
  };
  vtr::task<void> read_lines(vtr::io::cancel_token until) {
    while (true) {
      const auto got = co_await keys.read_line(until);
      if (!got)
        co_return;
      log.push_back({true, std::string(got->view())});
      if (compute_after_line != 0)
        co_await pause{this};
    }
  }
  void begin_reading() {
    if (program.valid() && !program.done())
      return;
    program = {};
    stop.emplace();
    program = read_lines(stop->token());
    program.handle().resume();
    look_for_causes(); // it may be stopped before the next turn
  }
  void stop_reading() {
    if (stop)
      stop->request_cancel();
    host.idle(2 * ticks_per_ms);
  }
  // The time in which the program computes: the computer goes on, but for its reads.
  std::optional<std::uint64_t> computes_until{};
  void compute() {
    if (computes == nullptr)
      return;
    if (!computes_until)
      computes_until = cable.now() + std::exchange(compute_after_line, 0) * ticks_per_ms;
    stuck = !says_meanwhile && cable.now() < *computes_until;
    if (cable.now() < *computes_until)
      return;
    computes_until.reset();
    look_for_causes();
    std::exchange(computes, nullptr).resume();
  }

  // One frame of the computer's time: it takes some of the text, or none, and sends what is due.
  void turn(bool reads) {
    compute();
    look_for_causes();
    if (reads && open)
      for (const char c : take_one()) {
        if (c == '\x02' && asks_late)
          asked_until = cable.now() + 110 * ticks_per_ms;
        if (echoes)
          echo(c);
        const bool letter = c != '\r' && c != '\n';
        if (letter && !echoes)
          silently = c == '[' || c == 'W' ? shown::boards : silently;
        if (letter && !echoes && silently == shown::nothing)
          silently = shown::typed;
        if (c == '\n' || (letter && echoes))
          silently = shown::nothing;
      }
    std::string part;
    for (const byte& one : out) {
      if (one.due > cable.now() || part.size() == packet)
        break;
      part.push_back(one.what);
    }
    if (!part.empty() && host.out(2, std::as_bytes(std::span(part))) == answer::ack)
      for (std::size_t n = 0; n < part.size(); ++n) {
        arrived(out.front());
        out.pop_front();
      }
    host.idle(250 * ticks_per_us);
  }
  void run(unsigned ms, bool reads = true) {
    for (const std::uint64_t end = cable.now() + ms * ticks_per_ms; cable.now() < end;)
      turn(reads);
  }
  void echo(char c) {
    const std::uint64_t due = cable.now() + lag * ticks_per_ms;
    const bool enter = (c == '\r' || c == '\n') && silently == shown::typed;
    const auto push = [&](char one) {
      out.push_back({.due = due, .what = one, .typed = false, .enter = enter});
    };
    if (c == '\r' || c == '\n') {
      push('\r');
      return push('\n');
    }
    if (static_cast<unsigned char>(c) < ' ') {
      push('^');
      return push(static_cast<char>(c ^ 0x40));
    }
    push(c);
  }
  bool after_cr = false;
  void arrived(const byte& one) {
    const char c = one.what;
    arrived_at = cable.now();
    ++late_bytes;
    if (std::exchange(after_cr, c == '\r') && c == '\n')
      return;
    so_far.typed = so_far.typed && one.typed;
    so_far.some_typed = so_far.some_typed || one.typed;
    so_far.may_go = so_far.may_go || one.may_go;
    if (c != '\r' && c != '\n') {
      so_far.what.push_back(c);
      if (so_far.what.size() > vtr::usb_device::typed_line::most)
        so_far.may_go = caused = true;
      return;
    }
    // The Enter of such a line comes double too.
    if (so_far.what.empty() && !came.empty()) {
      const line& before = came.back();
      so_far.some_typed = so_far.some_typed || (!before.what.empty() && !before.typed &&
                                                (before.some_typed || before.again));
    }
    so_far.again = may_come_again() || (so_far.what.empty() && one.enter);
    came.push_back(std::exchange(so_far, {"", true}));
  }
  void type(std::string_view what) {
    for (const char c : what)
      out.push_back({cable.now(), c, true});
  }
  void broken_off() {
    out.clear();
    so_far = {"", true};
    after_cr = false;
  }
  // A request waits for the device, and the next one for that.
  void settle() {
    while (computes != nullptr && !says_meanwhile)
      run(1);
  }
  void raise(bool with_echo, bool twice) {
    settle();
    echoes = with_echo;
    echoed = echoed || echoes;
    open = true;
    (void)dtr(true);
    if (twice)
      (void)dtr(true);
  }
  // Linux waits with the end of a port until the device has taken all, up to a time.
  void close() {
    if (!open)
      return;
    for (unsigned n = 0; n < 40 && !out.empty(); ++n)
      run(1, false);
    settle();
    look_for_causes();
    // A closed port cannot be asked. When a line's first part was used before the board said its
    // own, and the rest is how that ends ("lamp on"), it may be the board's.
    const bool alike = std::any_of(came.begin(), came.end(), [](const line& one) {
      return one.typed && one.what.ends_with('n');
    });
    if (asks_late || alike)
      cause();
    for (line& one : came)
      one.untellable = one.untellable || echoed;
    (void)dtr(false);
    open = echoed = asks_late = false;
    forget_unread();
    broken_off();
  }
  // Before the first read nobody can say whether what came was typed: it goes with its opening, and
  // without a word.
  void forget_unread() {
    if (!served_a_read)
      came.clear();
  }
  void reset() {
    settle();
    cause();
    forget_unread();
    open = echoed = asks_late = false;
    broken_off();
    (void)host.meet();
  }

  // --- the judge -----------------------------------------------------------------------------
  std::string fault{};
  void judge() {
    std::size_t at = 0; // the lines before it are given, or known as lost
    bool told = false, noticed = false;
    // Since the last line that was given: one notice tells of all that was lost before the next.
    unsigned lost = 0, notices = 0;
    const auto may_be = [](const line& heard, const std::string& given) {
      const bool doubled = heard.some_typed && given.find_first_of("W[") == std::string::npos;
      return (heard.typed || doubled || heard.again) && heard.what == given;
    };
    const auto said = [](const std::string& what) { return "<" + what + ">"; };
    for (const entry& one : log) {
      // A notice right before a line may be of what came behind it: the reader goes on when a line
      // is ready, and the program has it a moment later.
      const bool after_notice = std::exchange(noticed, !one.given);
      if (!one.given) {
        if (!caused) {
          fault = "told of a loss, and there was none";
          return;
        }
        told = true;
        ++notices;
        continue;
      }
      std::size_t found = at;
      while (found < came.size() && !may_be(came[found], one.what))
        ++found;
      if (found == came.size()) {
        fault = "given, and not typed so, or out of order, or twice: " + said(one.what);
        return;
      }
      lost = 0;
      for (std::size_t n = at; n < found; ++n) {
        lost += came[n].typed && !came[n].untellable ? 1 : 0;
        if (came[n].typed && !came[n].may_go) {
          fault = "lost without a cause: " + said(came[n].what);
          return;
        }
      }
      if (lost != 0 && !told) {
        fault = "lost without a word before " + said(one.what) + ": " + said(came[at].what);
        return;
      }
      at = found + 1;
      // With a loss before it one of them is of that, and only a second one of what came behind.
      told = after_notice && notices > (lost != 0 ? 1u : 0u);
      notices = 0;
    }
    for (std::size_t n = at; n < came.size(); ++n)
      if (came[n].typed) {
        fault = "not heard at the end: " + said(came[n].what);
        return;
      }
  }
};

// The worlds that a seed chooses from. Each flag adds what can happen.
struct kinds {
  bool echo = true, resets = true, computes = true, again = true;
  bool echo_comes_on = true; // in an open port, with a new opening beside it or without a sign
};

std::string live(std::uint32_t seed, const kinds& may, std::string& story) {
  world w(seed);
  unsigned typed = 0, said = 0;
  w.lag = w.random(4) == 0 ? w.random(60) : 0;
  w.packet = std::size_t{1} << w.random(7);
  // Enter in most terminals, in one that sends both, and the line end of a script.
  const std::string line_end = std::vector<std::string>{"\r", "\r\n", "\n"}[w.random(3)];
  w.crlf = line_end.size() == 2;
  const auto echo_now = [&] { return may.echo && w.random(3) == 0; };
  const auto note = [&](const char* what, unsigned much = 0) {
    story += what;
    if (much != 0)
      story += std::to_string(much);
    story += ' ';
  };
  if (w.random(2) == 0)
    w.begin_reading();
  if (!w.plug_in())
    return "the computer does not meet the device";
  for (unsigned step = 0; step < 25; ++step) {
    if (may.echo_comes_on && w.open && !w.echoes && w.random(8) == 0) {
      note("echo-on"); // a program beside it ends, and puts back what it found
      w.echoes = w.echoed = true;
    }
    switch (w.random(14)) {
    case 0:
    case 1: { // open, perhaps beside another program
      if (w.open && !may.again)
        break;
      const bool echo = w.open ? (w.echoes || may.echo_comes_on) && w.random(2) == 0 : echo_now();
      note(w.open ? (echo ? "again-echo" : "again") : (echo ? "open-echo" : "open"));
      w.raise(echo, may.again && w.random(3) == 0);
      break;
    }
    case 2:
      note("close");
      w.close();
      break;
    case 3:
      if (may.resets && w.random(3) == 0) {
        note("reset");
        w.reset();
      }
      break;
    case 4: { // the computer takes nothing for a while
      const unsigned ms = 1 + w.random(150);
      note("stall", ms);
      w.run(ms, false);
      break;
    }
    case 5:
    case 6: {
      const unsigned ms = 1 + w.random(w.random(5) == 0 ? 1500 : 150);
      note("run", ms);
      w.run(ms);
      break;
    }
    case 7:
      note("say");
      w.text.add("W" + std::to_string(++said) + " lamp on\n");
      break;
    case 8:
      note("read");
      w.begin_reading();
      break;
    case 9:
      note("stop");
      w.stop_reading();
      break;
    case 10: // the program is away for longer than it may, or computes without a poll
      if (!may.computes)
        break;
      if (w.random(2) == 0) {
        const unsigned ms = 3000 + w.random(5000);
        note("stop-for", ms);
        w.stop_reading();
        w.run(ms);
      } else {
        w.compute_after_line = 1 + w.random(8000);
        if (w.computes == nullptr)
          w.says_meanwhile = w.random(2) == 0;
        note(w.says_meanwhile ? "say-and-compute-next" : "compute-next", w.compute_after_line);
      }
      break;
    default: { // a line, a half, or several
      if (!w.open)
        break;
      std::string what;
      for (unsigned n = 1 + w.random(3); n != 0; --n) {
        what += "T" + std::to_string(++typed);
        // Letters that hardly another line ends with: then it would be asked about.
        for (unsigned more = w.random(30) + (w.random(12) == 0 ? 80 : 0); more != 0; --more)
          what += static_cast<char>('a' + w.random(26));
        what += line_end;
      }
      if (w.random(3) == 0)
        what.resize(what.size() - line_end.size() - w.random(3)); // its end comes later, or never
      note("type", static_cast<unsigned>(what.size()));
      w.type(what);
      w.run(w.random(20), w.random(4) != 0);
    }
    }
  }
  // Whatever it was: a terminal without an echo that is opened now is heard.
  w.compute_after_line = 0;
  while (w.computes != nullptr)
    w.run(1);
  w.run(1); // the end of what it computes, and of a read that was stopped meanwhile
  w.begin_reading();
  w.run(200);
  w.close();
  w.run(50);
  w.raise(false, false);
  w.run(600);
  w.type("last\r");
  w.run(100);
  w.judge();
  if (w.fault.empty() && (w.log.empty() || w.log.back().what != "last"))
    w.fault = "the last line is not heard";
  if (w.fault.empty())
    w.fault = w.wrong();
  if (!w.fault.empty()) {
    story += "\n    came:";
    for (const world::line& one : w.came)
      story += (one.typed ? " <" : " (") + one.what + (one.typed ? ">" : ")");
    story += "\n    log:";
    for (const entry& one : w.log)
      story += one.given ? " <" + one.what + ">" : " " + one.what.substr(0, 40);
  }
  return w.fault;
}

// Under a sanitizer a world takes five times as long.
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
constexpr bool slow = true;
#elif defined(__has_feature)
constexpr bool slow = __has_feature(address_sanitizer) || __has_feature(thread_sanitizer);
#else
constexpr bool slow = false;
#endif

void search(const char* name, std::uint32_t seeds, const kinds& may) {
  unsigned bad = 0;
  seeds /= slow ? 5 : 2; // GCC's unoptimized build takes half a minute for these
  for (std::uint32_t seed = 1; seed <= seeds; ++seed) {
    std::string story;
    const std::string fault = live(seed, may, story);
    if (fault.empty())
      continue;
    if (++bad <= 5)
      std::fprintf(stderr, "  %s, seed %u: %s\n    %s\n", name, static_cast<unsigned>(seed),
                   fault.c_str(), story.c_str());
  }
  if (bad != 0)
    std::fprintf(stderr, "  %s: %u of %u worlds\n", name, bad, static_cast<unsigned>(seeds));
  CHECK_EQ(bad, 0u);
}

} // namespace

TEST_CASE("usb-device typing at random: one terminal at a time, and a program that reads") {
  search(
      "plain", 300,
      {.echo = false, .resets = false, .computes = false, .again = false, .echo_comes_on = false});
}

TEST_CASE("usb-device typing at random: a second program opens the port beside the first") {
  search(
      "again", 300,
      {.echo = false, .resets = false, .computes = false, .again = true, .echo_comes_on = false});
}

TEST_CASE("usb-device typing at random: an echo that comes on in an open port") {
  search("echo comes on", 600,
         {.echo = false, .resets = false, .computes = false, .again = true, .echo_comes_on = true});
}

TEST_CASE("usb-device typing at random: resets of the bus") {
  search("resets", 300,
         {.echo = false, .resets = true, .computes = true, .again = false, .echo_comes_on = false});
}

TEST_CASE("usb-device typing at random: ports that echo, and a computer that stalls") {
  search(
      "echo", 300,
      {.echo = true, .resets = false, .computes = false, .again = false, .echo_comes_on = false});
}

TEST_CASE("usb-device typing at random: a program that computes") {
  search(
      "computes", 300,
      {.echo = false, .resets = false, .computes = true, .again = false, .echo_comes_on = false});
}

TEST_CASE("usb-device typing at random: all of it") { search("all", 600, {}); }
