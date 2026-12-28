// serial::port against two plain models, for the fuzz target and the test: a device that sends at
// the wire's speed, a cable, a UART and a loop, all driven by the bytes of an input. The first byte
// chooses the baud rate (300, 1,200, 9,600 or 115,200) and whether the port is told that the device
// is never silent for long (line_rules::silence). Of the others:
//
//   'a' to 'h'  the device pauses, for two characters up to a minute
//   'O', 'I'    the cable is pulled, and plugged in: what is sent meanwhile is gone, and the UART
//               knows nothing of it
//   'S'         the port is stopped, or started again; the UART goes on without it
//   '|'         a look of the program's loop, which also looks before a pause and at the port's
//               deadlines
//   'D', 'E'    a character, and a line end, that arrive damaged
//   'B'         a BREAK
//   'L'         a character with a gap before it
//   '!', '?'    a character that is lost, and one that is damaged, of which the UART tells no place
//   all others  a character
//
// THE PROMISE is held against what the device sent, line by line: whatever a port gives was sent as
// one line, in this order. THE MODEL (`stream`) keeps all that arrived, with its times, and says
// afterwards which lines a port with room for all has to give: exactly those that lie between two
// line ends and have in them no flaw, no part of a look that told of a loss without a place, and no
// pause that is too long, and whose beginning is no doubtful one.
//
// WHAT IT FORGIVES, since no port can see it (port.hpp says so to the user):
//   - a cable that comes back too soon: 'I' waits until the pause is one that the port can tell,
//     and where the port has no `silence`, for the device to be between two lines;
//   - a device that pauses in a line for longer than line_pause(): a pause there is shortened.
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/serial/port.hpp>
#include <vtr/serial/testing/sim_receiver.hpp>
#include <vtr/time/time.hpp>

namespace serial_port_check {

using vtr::serial::character;
using vtr::serial::flaw;
using vtr::time::duration;
using vtr::time::instant;
using vtr::time::milliseconds;
using lines = std::vector<std::string>;

struct verdict {
  std::string_view wrong; // empty: nothing
  std::size_t given = 0, dropped = 0;
};

// What is wrong with `got`, when `good` are the lines that a port with room gives.
inline std::string_view compare(const lines& got, const lines& good) {
  std::size_t at = 0;
  for (const std::string& line : got) {
    if (at == good.size() || line != good[at])
      return "a line that the model does not give";
    ++at;
  }
  return at == good.size() ? "" : "a good line is missing";
}

// Whether `got` is `good` with some of them left out.
inline bool is_part_of(const lines& got, const lines& good) {
  std::size_t at = 0;
  for (const std::string& line : got) {
    while (at < good.size() && good[at] != line)
      ++at;
    if (at++ >= good.size())
      return false;
  }
  return true;
}

// What the device has sent.
struct device {
  lines sent{};
  std::string line{};

  void sends(char c) {
    if (c != '\r' && c != '\n')
      line += c;
    else if (!line.empty())
      sent.push_back(std::exchange(line, {}));
  }
};

// The model of what arrived.
class stream {
public:
  stream(duration pause, duration silence) : pause_(pause), silence_(silence) {}

  // The port was started. What it had not looked at is thrown away.
  void start(instant now) {
    bool held = std::exchange(lost_, false);
    while (!all_.empty() && all_.back().look == look_ && !all_.back().start) {
      all_.pop_back();
      held = true;
    }
    all_.push_back({.start = true, .held = held, .look = look_, .at = now});
    end_look(now);
    silent_ = false;
    settled_ = now + pause_;
  }
  void add(character what) {
    if (what.placed)
      all_.push_back({.what = what, .silent = silent_, .look = look_});
    else
      lost_ = true;
  }
  // All that was added is taken: the UART said that it has nothing more, or told its last flaw.
  void end_look(instant now) {
    if (lost_)
      all_.push_back({.what = {0, flaw::lost, false}, .silent = silent_, .look = look_});
    const bool any = !all_.empty() && all_.back().look == look_;
    silent_ = silent_ || (!any && now >= settled_);
    looks_.push_back({lost_, now});
    lost_ = false;
    ++look_;
  }
  [[nodiscard]] lines good() const {
    lines out;
    std::string line;
    bool bad = false;   // the line that is coming is not to be given
    bool begun = false; // something of it has come
    bool first = false; // nothing has come since the start
    char before = 0;
    instant last{};
    for (const event& each : all_) {
      if (each.start) {
        line.clear();
        bad = begun = each.held;
        first = !each.held;
        before = 0;
        last = each.at;
        continue;
      }
      const bool looked = each.look < looks_.size();
      const instant now = looked ? looks_[each.look].at : last;
      const duration gap = now - std::exchange(last, now);
      const bool good_one = each.what.what == flaw::none;
      const char c = good_one ? each.what.value : '\0';
      const bool rest_of_end = c == '\n' && good_one && before == '\r';
      const bool ends = good_one && (c == '\r' || c == '\n');
      before = c;
      if (rest_of_end)
        continue;
      if (begun)
        bad |= gap >= pause_;
      else if (!ends)
        bad |= (first && !each.silent) || (silence_.ns > 0 && gap >= silence_);
      first = false;
      bad |= !good_one || (looked && looks_[each.look].lossy);
      begun = true;
      if (!good_one)
        continue;
      if (!ends) {
        line += c;
        continue;
      }
      if (!bad && !line.empty() && looked)
        out.push_back(line);
      line.clear();
      bad = begun = false;
    }
    return out;
  }

private:
  struct event {
    character what{};
    bool start = false, held = false; // the start of the port, and whether something waited then
    bool silent = false;              // the line had been silent since the start
    std::size_t look = 0;
    instant at{};
  };
  struct a_look {
    bool lossy;
    instant at;
  };
  duration pause_, silence_;
  std::vector<event> all_;
  std::vector<a_look> looks_;
  std::size_t look_ = 0;
  instant settled_{};
  bool lost_ = false, silent_ = false;
};

struct hand_clock {
  instant at{};
  [[nodiscard]] instant now() const noexcept { return at; }
};

// A port of `Characters`, its UART, and a task that reads all lines.
template <std::size_t Characters>
struct side {
  vtr::serial::testing::sim_receiver wire{};
  vtr::serial::port<vtr::serial::testing::sim_receiver&, Characters> port;
  vtr::io::cancel_source stop{};
  lines got{};
  std::array<char, 2048> room{}; // longer than the longest input

  explicit side(hand_clock& clock) : port(clock, wire) {}
  ~side() {
    stop.request_cancel();
    (void)port.poll();
    port.stop();
  }
  void start(vtr::serial::line_rules rules) {
    wire.depth = SIZE_MAX;
    port.start(rules);
    vtr::start_detached(read());
  }
  // The UART goes on without it, and holds what a real one does.
  void halt() {
    wire.depth = 64;
    port.stop();
  }
  // Until the stop: a port that was stopped has no more lines.
  vtr::task<void> read() {
    try {
      for (;;) {
        const auto line = co_await port.read_line(room, stop.token());
        if (!line)
          break;
        got.emplace_back(*line);
      }
    } catch (const vtr::state_conflict&) { // stopped
    }
  }
  // One look. True when the UART ran empty. One that ends at the port's limit may have been told of
  // a flaw and not of "nothing": what comes after that is not in doubt, so it is an end for
  // `model`.
  bool look(instant now, stream* model = nullptr) {
    const unsigned before = wire.nothings;
    const bool owes = !wire.untold.empty();
    (void)port.poll();
    const bool empty = wire.nothings != before;
    if (model != nullptr && (empty || (owes && wire.untold.empty())))
      model->end_look(now);
    return empty;
  }
};

// The device, the cable and the loop (above).
class bench {
public:
  explicit bench(std::uint8_t how)
      : baud_(std::array<std::uint32_t, 4>{300, 1'200, 9'600, 115'200}[how & 3u]),
        each_(vtr::serial::testing::character_time(baud_)), pause_(vtr::serial::line_pause(baud_)),
        silence_((how & 4u) != 0 ? vtr::time::seconds(2) : duration{}), roomy_(clock_),
        narrow_(clock_), model_(pause_, silence_) {
    roomy_.wire.rate = narrow_.wire.rate = baud_;
    start();
    pause(pause_); // the port sees that the line is silent
  }

  void happens(std::uint8_t byte) {
    static constexpr std::array<duration, 7> pauses{
        milliseconds(15),  milliseconds(25),   milliseconds(60),     milliseconds(150),
        milliseconds(900), milliseconds(3500), vtr::time::minutes(1)};
    const char step = static_cast<char>(byte);
    switch (step) {
    case '|':
      return look();
    case 'a':
      return pause(each_ * 2);
    case 'b':
    case 'c':
    case 'd':
    case 'e':
    case 'f':
    case 'g':
    case 'h':
      return pause(pauses[static_cast<std::size_t>(step - 'b')]);
    case 'O':
      if (connected_) {
        look(); // the loop comes round before the cable is back
        came_ = clock_.at;
      }
      connected_ = back_ = false;
      return;
    case 'I':
      back_ = !connected_;
      return;
    case 'S':
      return listening_ ? stop() : start();
    case 'D':
      return sends(step, {step, flaw::damaged});
    case 'E':
      return sends('\n', {'\n', flaw::damaged});
    case 'B':
      return arrives({0, flaw::line_break});
    case 'L':
      return sends(step, {step, flaw::lost});
    case '!':
      return sends(step, {0, flaw::lost, false});
    case '?':
      return sends(step, {0, flaw::damaged, false});
    default:
      return sends(step, {step});
    }
  }

  verdict ends() {
    if (!listening_)
      start();
    look();
    verdict out{wrong_, roomy_.got.size(), roomy_.port.stats().dropped()};
    if (out.wrong.empty() && !is_part_of(roomy_.got, device_.sent))
      out.wrong = "a line that the device did not send";
    if (out.wrong.empty() && !is_part_of(narrow_.got, device_.sent))
      out.wrong = "a small port gave a line that the device did not send";
    const lines good = model_.good();
    if (out.wrong.empty())
      out.wrong = compare(roomy_.got, good);
    if (out.wrong.empty() && !is_part_of(narrow_.got, good))
      out.wrong = "a small port gave a line that the model does not give";
    if (out.wrong.empty() && roomy_.port.stats().lines != roomy_.got.size())
      out.wrong = "the count of lines";
    return out;
  }

private:
  void start() {
    const vtr::serial::line_rules rules{.silence = silence_};
    rest_ = !roomy_.wire.held.empty() || !roomy_.wire.untold.empty();
    model_.start(clock_.at);
    roomy_.start(rules);
    narrow_.start(rules);
    came_ = clock_.at;
    listening_ = true;
  }
  void stop() {
    look();
    roomy_.halt();
    narrow_.halt();
    listening_ = false;
  }
  void look() {
    if (!listening_)
      return;
    while (!roomy_.look(clock_.at, &model_)) {
    }
    while (!narrow_.look(clock_.at)) {
    }
  }
  // Time goes on, and the loop looks when a port asks for it.
  void pass(duration time) {
    const instant until = clock_.at + time;
    for (int looks = 0;; ++looks) {
      const instant a = roomy_.port.next_deadline(), b = narrow_.port.next_deadline();
      const instant due = a < b ? a : b;
      if (due > until)
        break;
      if (looks == 100) {
        wrong_ = "a port asks for a look again and again";
        break;
      }
      if (clock_.at < due)
        clock_.at = due;
      look();
    }
    clock_.at = until;
  }
  void pause(duration time) {
    look();
    if (connected_ && !device_.line.empty()) {
      const duration most = pause_ - each_ - milliseconds(1) - (clock_.at - sent_);
      time = most.ns < 0 ? duration{} : time < most ? time : most;
    }
    pass(time);
  }
  void sends(char c, character what) {
    if (back_ && comes_back()) {
      connected_ = true;
      back_ = false;
    }
    pass(each_);
    device_.sends(c);
    sent_ = clock_.at;
    arrives(what);
  }
  // Whether a port can tell that the cable was out.
  [[nodiscard]] bool comes_back() const {
    const duration out = clock_.at - came_;
    if (rest_)
      return out >= pause_;
    return silence_.ns > 0 ? out >= silence_ : device_.line.empty();
  }
  void arrives(character what) {
    if (!connected_)
      return;
    model_.add(what);
    roomy_.wire.arrives(what);
    narrow_.wire.arrives(what);
    came_ = clock_.at;
    rest_ = what.what != flaw::none || (what.value != '\r' && what.value != '\n');
  }

  std::uint32_t baud_;
  duration each_, pause_, silence_;
  hand_clock clock_{};
  side<2048> roomy_;
  side<16> narrow_;
  stream model_;
  device device_{};
  std::string_view wrong_{};
  instant sent_{}, came_{};              // when the device last sent, and something last arrived
  bool rest_ = false;                    // the line that arrives is not at its end
  bool connected_ = true, back_ = false; // the cable; `back_`: as soon as a port can tell
  bool listening_ = false;
};

inline verdict check(std::span<const std::uint8_t> input) {
  input = input.first(input.size() < 1500 ? input.size() : 1500);
  bench on(input.empty() ? std::uint8_t{3} : input[0]);
  for (const std::uint8_t byte : input.subspan(input.empty() ? 0 : 1))
    on.happens(byte);
  return on.ends();
}

} // namespace serial_port_check
