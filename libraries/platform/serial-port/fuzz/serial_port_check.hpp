// serial::port against two plain models, for the fuzz target and the test: a device that sends at
// the wire's speed, a cable, a UART and a loop, all driven by the bytes of an input. The first byte
// chooses the baud rate (300, 1,200, 9,600 or 115,200) and when the UART interrupts: at each
// character, or as a PL011, at 16 characters or after 32 quiet bit times. Of the others:
//
//   'a' to 'h'  the device pauses, for two characters up to a minute
//   'O', 'I'    the cable is pulled, and plugged in: what is sent meanwhile is gone, and the UART
//               knows nothing of it
//   'S'         the port is stopped, or started again; the UART goes on without it
//   '~', '|'    the loop stands still from now on, and comes round again, with a look. Else it
//               looks when the UART interrupts and at the port's deadlines, and at once
//   'D', 'E'    a character, and a line end, that arrive damaged
//   'B'         a BREAK
//   'L'         a character with a gap before it
//   '!', '?'    a character that is lost, and one that is damaged, of which the UART tells no place
//   all others  a character
//
// THE PROMISE is held against what the device sent, line by line: whatever a port gives was sent as
// one line, in this order. THE MODEL (`stream`) keeps all that arrived, at the time that it arrived
// and not at the time that somebody looked. It says afterwards which lines a port with room for all
// has to give: each that lies between two line ends and has in it no flaw, no part of a look that
// told of a loss without a place, and no pause that is too long, and whose beginning is no doubtful
// one. One with a pause that is too long it may give or not, and it must not give the others.
//
// WHAT IT FORGIVES, since no port can see it (port.hpp says so to the user):
//   - a cable that is plugged in while the device sends: 'I' waits for the device to be between two
//     lines, unless the port was in the middle of one and has seen that it stopped;
//   - a cable that comes back before the port can see that a line stopped, which is when a look
//     found nothing line_pause() after the one that found the line's last character. A loop that
//     stands still sees it later;
//   - a device that pauses in a line for longer than line_pause(): a pause there is shortened.
// The UART holds all that comes while the loop stands still, more than a real one. So a stop looks
// first when it holds more than those do: start() throws away no more than a poll takes.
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

// A line that a port gives, if `required`, or that it may give.
struct model_line {
  std::string text;
  bool required = true;
};

// What is wrong with `got`, when `good` are the lines that a port with room gives.
inline std::string_view compare(const lines& got, const std::vector<model_line>& good) {
  // How many of `got` can be explained by the lines of `good` so far, in ascending order: more than
  // one number when a line that may be given has the text of the next one.
  std::vector<std::size_t> explained{0}, next;
  for (const model_line& line : good) {
    next.clear();
    for (const std::size_t count : explained) {
      if (!line.required && (next.empty() || next.back() != count))
        next.push_back(count);
      if (count < got.size() && got[count] == line.text)
        next.push_back(count + 1);
    }
    if (next.empty())
      return "a good line is missing, or one that the model does not give is there";
    explained.swap(next);
  }
  return explained.back() == got.size() ? "" : "a line that the model does not give";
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
  explicit stream(duration pause) : pause_(pause) {}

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
  void add(character what, instant now) {
    if (what.placed)
      all_.push_back({.what = what, .silent = silent_, .look = look_, .at = now});
    else
      lost_ = true;
  }
  // All that was added is taken: the UART said that it has nothing more, or told its last flaw.
  void end_look(instant now) {
    if (lost_)
      all_.push_back({.what = {0, flaw::lost, false}, .silent = silent_, .look = look_, .at = now});
    const bool any = !all_.empty() && all_.back().look == look_;
    silent_ = silent_ || (!any && now >= settled_);
    lossy_.push_back(lost_);
    lost_ = false;
    ++look_;
  }
  [[nodiscard]] std::vector<model_line> good() const {
    std::vector<model_line> out;
    std::string line;
    bool bad = false;     // the line that is coming is not to be given
    bool stopped = false; // it paused for too long: a port that saw it does not give it
    bool begun = false;   // something of it has come
    bool first = false;   // nothing has come since the start
    char before = 0;
    instant last{};
    for (const event& each : all_) {
      const duration gap = each.at - std::exchange(last, each.at);
      if (each.start) {
        line.clear();
        bad = begun = each.held;
        first = !each.held;
        stopped = false;
        before = 0;
        continue;
      }
      const bool looked = each.look < lossy_.size();
      const bool good_one = each.what.what == flaw::none;
      const char c = good_one ? each.what.value : '\0';
      const bool rest_of_end = c == '\n' && good_one && before == '\r';
      const bool ends = good_one && (c == '\r' || c == '\n');
      before = c;
      if (rest_of_end)
        continue;
      if (begun)
        stopped |= gap >= pause_;
      else if (!ends)
        bad |= first && !each.silent;
      first = false;
      bad |= !good_one || (looked && lossy_[each.look]);
      begun = true;
      if (!good_one)
        continue;
      if (!ends) {
        line += c;
        continue;
      }
      if (!bad && !line.empty() && looked)
        out.push_back({line, !stopped});
      line.clear();
      bad = begun = stopped = false;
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
  duration pause_;
  std::vector<event> all_;
  std::vector<bool> lossy_; // for each look, whether it told of a loss without a place
  std::size_t look_ = 0;
  instant settled_{};
  bool lost_ = false, silent_ = false;
};

constexpr std::size_t most_held = 64; // characters, by the largest UART of these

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
  void start() {
    wire.depth = SIZE_MAX;
    port.start();
    vtr::start_detached(read());
  }
  // The UART goes on without it, and holds what a real one does.
  void halt() {
    wire.depth = most_held;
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
        quiet_((how & 4u) != 0 ? each_ * 32 / 10 : duration{}), full_((how & 4u) != 0 ? 16 : 1),
        roomy_(clock_), narrow_(clock_), model_(pause_) {
    roomy_.wire.rate = narrow_.wire.rate = baud_;
    start();
    pass(pause_); // the port sees that the line is silent
  }

  void happens(std::uint8_t byte) {
    static constexpr std::array<duration, 7> pauses{
        milliseconds(15),  milliseconds(25),   milliseconds(60),     milliseconds(150),
        milliseconds(900), milliseconds(3500), vtr::time::minutes(1)};
    const char step = static_cast<char>(byte);
    switch (step) {
    case '|':
      late_ = false;
      return look();
    case '~':
      late_ = true;
      return;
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
    const std::vector<model_line> good = model_.good();
    if (out.wrong.empty())
      out.wrong = compare(roomy_.got, good);
    lines all;
    for (const model_line& line : good)
      all.push_back(line.text);
    if (out.wrong.empty() && !is_part_of(narrow_.got, all))
      out.wrong = "a small port gave a line that the model does not give";
    if (out.wrong.empty() && roomy_.port.stats().lines != roomy_.got.size())
      out.wrong = "the count of lines";
    return out;
  }

private:
  void start() {
    rest_ = !roomy_.wire.held.empty() || !roomy_.wire.untold.empty();
    saw_a_stop_ = false;
    model_.start(clock_.at);
    roomy_.start();
    narrow_.start();
    took_ = clock_.at;
    listening_ = true;
  }
  void stop() {
    if (roomy_.wire.held.size() > most_held)
      look();
    roomy_.halt();
    narrow_.halt();
    listening_ = false;
  }
  void look() {
    if (!listening_)
      return;
    if (!roomy_.wire.held.empty() || !roomy_.wire.untold.empty())
      took_ = clock_.at;
    else if (clock_.at - took_ >= pause_)
      saw_a_stop_ = true;
    while (!roomy_.look(clock_.at, &model_)) {
    }
    while (!narrow_.look(clock_.at)) {
    }
  }
  // When the loop looks next, unless it stands still.
  [[nodiscard]] instant next_look() const {
    if (late_ || !listening_)
      return instant::max();
    instant due = roomy_.port.next_deadline();
    if (narrow_.port.next_deadline() < due)
      due = narrow_.port.next_deadline();
    const bool waits = !roomy_.wire.held.empty() || !roomy_.wire.untold.empty();
    return waits && came_ + quiet_ < due ? came_ + quiet_ : due;
  }
  void pass(duration time) {
    const instant until = clock_.at + time;
    for (int looks = 0; next_look() <= until; ++looks) {
      if (looks == 100) {
        wrong_ = "a port asks for a look again and again";
        break;
      }
      if (clock_.at < next_look())
        clock_.at = next_look();
      look();
    }
    clock_.at = until;
  }
  void pause(duration time) {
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
  // Whether a port can tell that the cable was out, or nothing is wrong when it cannot.
  [[nodiscard]] bool comes_back() const { return rest_ ? saw_a_stop_ : device_.line.empty(); }
  void arrives(character what) {
    if (!connected_)
      return;
    model_.add(what, clock_.at);
    roomy_.wire.arrives(what);
    narrow_.wire.arrives(what);
    came_ = clock_.at;
    saw_a_stop_ = false;
    rest_ = what.what != flaw::none || (what.value != '\r' && what.value != '\n');
    if (!late_ && roomy_.wire.held.size() >= full_)
      look();
  }

  std::uint32_t baud_;
  duration each_, pause_;
  duration quiet_;   // the UART interrupts when nothing came for so long,
  std::size_t full_; // and when it holds so many characters
  hand_clock clock_{};
  side<2048> roomy_;
  side<16> narrow_;
  stream model_;
  device device_{};
  std::string_view wrong_{};
  instant sent_{}, came_{};              // when the device last sent, and something last arrived
  instant took_{};                       // the last look that found something, or the start
  bool saw_a_stop_ = false;              // a look found nothing a pause after that
  bool rest_ = false;                    // the line that arrives is not at its end
  bool connected_ = true, back_ = false; // the cable; `back_`: as soon as a port can tell
  bool listening_ = false;
  bool late_ = false; // the loop stands still
};

inline verdict check(std::span<const std::uint8_t> input) {
  input = input.first(input.size() < 1500 ? input.size() : 1500);
  bench on(input.empty() ? std::uint8_t{3} : input[0]);
  for (const std::uint8_t byte : input.subspan(input.empty() ? 0 : 1))
    on.happens(byte);
  return on.ends();
}

} // namespace serial_port_check
