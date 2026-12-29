// What a computer may do to a program that reads what is typed, from the bytes of an input, and
// what must hold all the same: a line has at most 80 bytes and no control character, the device is
// never misused, and in a new opening without an echo a line is heard. For the fuzz target and its
// test.
//
// An input is a row of steps, a byte each, taken modulo 9; behind the 64th all is skipped.
//   0 DTR on   1 DTR off   2 a packet: a byte for its size, then what is in it
//   3 the port reads for up to 64 ms, a byte   4 time without a read, a byte squared times 100 us
//   5 its echo goes on or off   6 a reset of the bus, and a meeting   7 the program says a line
//   8 what the program does next: reads lines, reads keys, or reads nothing
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/usb_device/serial.hpp>
#include <vtr/usb_device/testing/hand_host.hpp>
#include <vtr/usb_device/testing/plain_controller.hpp>
#include <vtr/usb_device/testing/wire.hpp>
#include <vtr/usb_device/typing.hpp>

namespace usb_device_typing_check {

using namespace vtr::usb_device::testing;

struct verdict {
  std::string wrong{}; // empty when all held
  unsigned steps = 0, lines = 0, keys = 0;
};

class world {
public:
  // `drops`: the last line does not reach the device, which the check has to find.
  explicit world(std::span<const std::uint8_t> input, bool drops) : in_(input), drops_(drops) {}
  world(const world&) = delete;
  world& operator=(const world&) = delete;
  ~world() { program_ = {}; }

  verdict run() {
    host_.busy_step = 4 * ticks_per_us;
    host_.idle_step = steps_of;
    device_.connect();
    (void)host_.meet();
    begin(0);
    while (!in_.empty() && out_.steps < 64) {
      ++out_.steps;
      step(byte() % 9);
    }
    finish();
    return out_;
  }

private:
  static constexpr std::uint64_t steps_of = 1 * ticks_per_ms; // between two polls, so one is cheap

  std::uint8_t byte() {
    if (in_.empty())
      return 0;
    const std::uint8_t first = in_.front();
    in_ = in_.subspan(1);
    return first;
  }
  vtr::task<void> read_lines(vtr::io::cancel_token until) {
    while (const auto line = co_await keys_.read_line(until)) {
      ++out_.lines;
      last_ = line->view();
      if (last_.size() > vtr::usb_device::typed_line::most)
        wrong("a line is too long");
      if (std::ranges::any_of(last_, [](unsigned char c) { return c < ' ' || c == 0x7f; }))
        wrong("a control character is in a line");
      text_.add(last_);
      text_.add("?\n");
    }
  }
  vtr::task<void> read_keys(vtr::io::cancel_token until) {
    while (const auto key = co_await keys_.read(until)) {
      ++out_.keys;
      if (*key == '\0' || *key == '\r')
        wrong("a key that is none");
    }
  }
  void begin(unsigned how) {
    if (stop_)
      stop_->request_cancel();
    host_.idle(1 * ticks_per_ms); // the read that was stopped ends
    program_ = {};
    stop_.reset();
    if (how % 3 == 2)
      return;
    stop_.emplace();
    program_ = how % 3 == 0 ? read_lines(stop_->token()) : read_keys(stop_->token());
    program_.handle().resume();
  }
  void dtr(bool on) {
    if (!on && std::exchange(dtr_, on))
      half_ = false;
    dtr_ = on;
    (void)host_.control({.request_type = 0x21,
                         .request = 0x22,
                         .value = static_cast<std::uint16_t>(on ? 1 : 0),
                         .index = 0,
                         .length = 0});
  }
  bool send(std::string_view what) {
    half_ = half_ || !dtr_;
    return host_.out(2, std::as_bytes(std::span(what))) == answer::ack;
  }
  // What the board says, and what of it comes back.
  void read(unsigned ms) {
    const std::uint64_t end = cable_.now() + ms * ticks_per_ms;
    while (cable_.now() < end) {
      if (const outcome got = host_.in(2); got.what == answer::data && echo_)
        for (const std::byte b : got.data.view())
          back_.push_back(static_cast<char>(b));
      const std::string_view part = std::string_view(back_).substr(0, 64);
      const bool sent = !part.empty() && send(part);
      if (sent)
        back_.erase(0, part.size());
      host_.idle((sent ? 250 : 1000) * ticks_per_us);
    }
  }
  void step(unsigned what) {
    switch (what) {
    case 0:
    case 1:
      return dtr(what == 0);
    case 2: {
      std::string packet(byte() % 65, '\0');
      for (char& c : packet)
        c = static_cast<char>(byte());
      (void)send(packet);
      return;
    }
    case 3:
      return read(1 + byte() % 64);
    case 4: {
      const std::uint64_t much = byte();
      host_.idle_step = std::max(steps_of, much * much * ticks_per_us); // a hundred at most
      host_.idle(much * much * 100 * ticks_per_us);
      host_.idle_step = steps_of;
      return;
    }
    case 5:
      echo_ = !echo_;
      return back_.clear();
    case 6:
      dtr_ = half_ = false;
      host_.reset();
      (void)host_.meet();
      return;
    case 7:
      text_.add("again\n");
      return;
    default:
      return begin(byte());
    }
  }
  // Somebody opens a terminal and types a line.
  void finish() {
    begin(0);
    echo_ = false;
    back_.clear();
    dtr(false);
    const bool half = half_;
    host_.idle(100 * ticks_per_ms);
    dtr(true);
    read(500);
    if (half) { // nobody told that its writer has left: typing.hpp, "What this cannot see"
      (void)send("\r");
      read(5);
    }
    last_.clear();
    for (const char c : std::string_view("last\r")) {
      if (!drops_ && !send({&c, 1}))
        wrong("a key was not taken");
      read(1);
    }
    read(5);
    if (last_ != "last")
      wrong("the last line is not heard, but \"" + last_ + "\"");
    for (const std::string& fault : host_.faults)
      wrong(fault);
    if (chip_.misuses != 0)
      wrong("the controller was misused");
  }
  void wrong(const std::string& what) { out_.wrong += what + "; "; }

  std::span<const std::uint8_t> in_;
  bool drops_;
  verdict out_{};
  std::string last_{}, back_{};
  bool echo_ = false;
  bool dtr_ = false;
  bool half_ = false; // something came without DTR, and may be half a line
  plain_controller chip_{};
  wire cable_{chip_};
  wire_clock clock_{cable_};
  vtr::usb_device::serial<256> text_{
      {.vendor = 0x1209, .product = 0x0001, .maker = "vtr", .name = "fuzz"}, clock_};
  vtr::usb_device::device<plain_controller, vtr::usb_device::serial<256>> device_{chip_, text_};
  vtr::usb_device::typing keys_{};
  std::optional<vtr::io::cancel_source> stop_{};
  vtr::task<void> program_{};
  hand_host host_{cable_, [this] {
                    device_.poll();
                    if (keys_.serve(text_, chip_))
                      device_.poll();
                    (void)keys_.resume();
                  }};
};

inline verdict check(std::span<const std::uint8_t> input, bool drops = false) {
  return world(input, drops).run();
}

} // namespace usb_device_typing_check
