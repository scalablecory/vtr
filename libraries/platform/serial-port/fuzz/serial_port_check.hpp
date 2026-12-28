// serial::port against a plain model, for the fuzz target and the test. Each byte of the input is
// one thing that happens: '|' is a look of the program's loop, 'D' a damaged character, 'B' a
// BREAK, 'L' a character with a gap before it, '!' and '?' a loss and a damaged character that the
// UART tells without a place, and every other byte is a character from the wire. The model keeps
// the whole stream and says afterwards which lines are whole:
//
//   A line is what lies between two line ends that arrived. It is bad if a flaw lies in it, or if
//   any part of it arrived in a look that told of a loss without a place.
//
// A port with room for all of it has to give exactly the good lines. One with 16 characters may
// miss some, but gives no other. The model says nothing of time (settle, patience): the line is
// silent before the first character, and the clock stands still.
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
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
      return "a line that nobody sent";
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

// The model.
class stream {
public:
  void add(character what) {
    if (what.placed)
      all_.push_back({what, look_});
    else
      lost_ = true;
  }
  // All that was added is taken: the UART said that it has nothing more, or told its last flaw.
  void end_look() {
    if (lost_)
      all_.push_back({{0, flaw::lost, false}, look_});
    lossy_.push_back(lost_);
    lost_ = false;
    ++look_;
  }
  [[nodiscard]] lines good() const {
    lines out;
    std::string line;
    bool bad = false;
    char before = 0;
    for (const auto& [what, look] : all_) {
      const bool in_lossy = look < lossy_.size() && lossy_[look];
      const bool rest_of_end = what.what == flaw::none && what.value == '\n' && before == '\r';
      before = what.what == flaw::none ? what.value : '\0';
      if (rest_of_end)
        continue;
      bad |= in_lossy || what.what != flaw::none;
      if (what.what != flaw::none)
        continue;
      if (what.value != '\r' && what.value != '\n') {
        line += what.value;
        continue;
      }
      if (!bad && !line.empty() && look < lossy_.size())
        out.push_back(line);
      line.clear();
      bad = false;
    }
    return out;
  }

private:
  struct event {
    character what;
    std::size_t look;
  };
  std::vector<event> all_;
  std::vector<bool> lossy_; // by look
  std::size_t look_ = 0;
  bool lost_ = false;
};

struct still_clock {
  vtr::time::instant at{};
  [[nodiscard]] vtr::time::instant now() const noexcept { return at; }
};

// A port of `Characters`, its UART, and a task that reads all lines.
template <std::size_t Characters>
struct side {
  still_clock clock{};
  vtr::serial::testing::sim_receiver wire{};
  vtr::serial::port<vtr::serial::testing::sim_receiver&, Characters> port{clock, wire};
  vtr::io::cancel_source stop{};
  lines got{};

  side() {
    wire.depth = SIZE_MAX;
    port.start();
    clock.at += vtr::serial::settle;
    (void)port.poll();
    vtr::start_detached(read());
  }
  ~side() {
    stop.request_cancel();
    (void)port.poll();
  }
  vtr::task<void> read() {
    std::array<char, 2048> room; // longer than the longest input
    for (;;) {
      const auto line = co_await port.read_line(room, stop.token());
      if (!line)
        break;
      got.emplace_back(*line);
    }
  }
  // One look. True when the UART ran empty. One that ends at the port's limit may have been told of
  // a flaw and not of "nothing": what comes after that is not in doubt, so it is an end for
  // `model`.
  bool look(stream* model = nullptr) {
    const unsigned before = wire.nothings;
    const bool owes = !wire.untold.empty();
    (void)port.poll();
    const bool empty = wire.nothings != before;
    if (model != nullptr && (empty || (owes && wire.untold.empty())))
      model->end_look();
    return empty;
  }
};

inline verdict check(std::span<const std::uint8_t> input) {
  input = input.first(input.size() < 1500 ? input.size() : 1500);
  side<2048> roomy;
  side<16> narrow;
  stream model;
  for (const std::uint8_t byte : input) {
    character what{static_cast<char>(byte)};
    switch (byte) {
    case '|':
      (void)roomy.look(&model);
      (void)narrow.look();
      continue;
    case 'D':
      what.what = flaw::damaged;
      break;
    case 'B':
      what = {0, flaw::line_break};
      break;
    case 'L':
      what.what = flaw::lost;
      break;
    case '!':
      what = {0, flaw::lost, false};
      break;
    case '?':
      what = {0, flaw::damaged, false};
      break;
    default:
      break;
    }
    model.add(what);
    roomy.wire.arrives(what);
    narrow.wire.arrives(what);
  }
  while (!roomy.look(&model)) {
  }
  while (!narrow.look()) {
  }
  const lines good = model.good();
  verdict out{compare(roomy.got, good), roomy.got.size(), roomy.port.stats().dropped()};
  if (out.wrong.empty() && roomy.port.stats().lines != roomy.got.size())
    out.wrong = "the count of lines";
  if (out.wrong.empty() && !is_part_of(narrow.got, good))
    out.wrong = "a small port gave a line that is not one";
  return out;
}

} // namespace serial_port_check
