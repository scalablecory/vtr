// A program that reads what is typed, on the bench's device, and ports that send back what they
// get: for the tests of typing.hpp.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/usb_device/typing.hpp>

#include "usb_device_bench.hpp"

namespace usb_device_tests {

// The program and its device; the test is the computer.
struct desk : bench {
  vtr::usb_device::typing keys{};
  std::vector<std::string> lines{}; // that the program was given
  std::string pressed{};            // and the keys
  std::string answer{};             // what it says to each line; the line comes behind it
  bool rested = true;               // since the last poll, or it computed
  vtr::task<void> program{};

  desk() {
    also = [this] {
      if (keys.serve(text, chip, std::exchange(rested, true)))
        device.poll();
      (void)keys.resume();
    };
  }
  void run(vtr::task<void> what) {
    program = std::move(what);
    program.handle().resume();
  }
  vtr::task<void> read_lines() {
    for (;;) {
      const auto line = co_await keys.read_line();
      lines.emplace_back(line.view());
      if (!answer.empty()) {
        text.add(answer);
        text.add(line);
        text.add("\n");
      }
    }
  }
  vtr::task<void> read_keys() {
    for (;;)
      pressed.push_back(co_await keys.read());
  }
  // The computer sends, a packet at a time, and waits when the device does not take one. False:
  // some of it is still in the computer after `patience_ms`.
  bool type(std::string_view what, std::size_t packet = 64, unsigned patience_ms = 20) {
    std::uint64_t end = cable.now() + patience_ms * ticks_per_ms;
    while (!what.empty()) {
      const std::string_view part = what.substr(0, packet);
      if (host.out(2, std::as_bytes(std::span(part))) == answer_ack) {
        what.remove_prefix(part.size());
        end = cable.now() + patience_ms * ticks_per_ms;
      } else if (cable.now() >= end) {
        return false;
      }
      host.idle(50 * ticks_per_us);
    }
    return true;
  }
  static constexpr auto answer_ack = vtr::usb_device::testing::answer::ack;
  // A terminal without an echo, until the board listens: the question goes out and has no answer.
  std::string open_terminal() { return open_and_read(250); }
  // The program reads lines, and a terminal is open.
  bool ready() {
    run(read_lines());
    return plug_in() && open_terminal() == "\x01\x02";
  }
};

using all = std::vector<std::string>;
inline constexpr std::string_view lost_text = "[some of what was typed is lost: type it again]\r\n";
inline constexpr std::string_view cut_text =
    "[some of what was typed is lost: press Enter, then type it again]\r\n";
inline constexpr std::string_view echo_text =
    "[this port sends back what the board says, so nothing that is typed here is heard. "
    "On Linux this ends it: stty -F /dev/ttyACM0 raw -echo]\r\n";

// The time that a program computes, until the test ends it.
struct moment {
  bool busy = true;
  std::coroutine_handle<> waits{};
  [[nodiscard]] bool await_ready() const noexcept { return !busy; }
  void await_suspend(std::coroutine_handle<> task) noexcept { waits = task; }
  void await_resume() const noexcept {}
  void end() {
    busy = false;
    waits.resume();
  }
};
// Reads one line, is busy for `work`, and reads on.
inline vtr::task<void> read_and_compute(desk& d, moment& work) {
  const auto first = co_await d.keys.read_line();
  d.lines.emplace_back(first.view());
  co_await work;
  co_await d.read_lines();
}

// A port of Linux before a terminal has set it up: what the board says comes back, as the line
// discipline shows it (n_tty.c: ECHO, ECHOCTL, ICRNL, ONLCR), or as it is.
struct echoing {
  desk* board;
  std::uint64_t lag;  // ticks until it is sent back
  std::size_t packet; // the most in one packet
  bool shows = true;  // a control character as '^' and a letter
  std::string seen{};
  std::uint64_t sent_back = 0;
  struct piece {
    std::uint64_t due;
    char what;
  };
  std::deque<piece> back{};

  void give_back(char c) {
    const auto push = [&](char one) { back.push_back({board->cable.now() + lag, one}); };
    if (!shows)
      return push(c);
    if (c == '\r' || c == '\n') {
      push('\r');
      return push('\n');
    }
    if (static_cast<unsigned char>(c) < ' ' || c == '\x7f') {
      push('^');
      return push(static_cast<char>(c ^ 0x40));
    }
    push(c);
  }
  void run(unsigned ms) {
    const std::uint64_t end = board->cable.now() + ms * ticks_per_ms;
    while (board->cable.now() < end) {
      for (const char c : board->take_one()) {
        seen.push_back(c);
        give_back(c);
      }
      std::string due;
      for (const piece& one : back)
        if (one.due <= board->cable.now() && due.size() < packet)
          due.push_back(one.what);
      if (!due.empty() && board->host.out(2, std::as_bytes(std::span(due))) == desk::answer_ack) {
        back.erase(back.begin(), back.begin() + static_cast<std::ptrdiff_t>(due.size()));
        sent_back += due.size();
      }
      board->host.idle(250 * ticks_per_us);
    }
  }
};

} // namespace usb_device_tests
