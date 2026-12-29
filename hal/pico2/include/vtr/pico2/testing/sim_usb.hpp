// The USB socket of a simulated Pico 2 (sim_pico.hpp), and a computer at the other end of its
// cable. Hosted tests only.
//
//   vtr::task<void> somebody(pico::testing::sim_computer& it, std::string& seen) {
//     co_await it.wait(time::milliseconds(300));
//     (void)co_await it.meet();                  // as a computer does with a new device
//     (void)co_await it.open();                  // a terminal is started
//     seen = co_await it.read(time::milliseconds(200));
//   }
//   pico::testing::sim_pico board;
//   std::string seen;
//   pico::testing::sim_computer pc(board.usb);
//   pc.begin(somebody(pc, seen));
//   ... the program runs on the board ...
//
// The computer goes on with the board's time, whatever the program does meanwhile: in the middle of
// a register access too.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/rp2350/testing/usb_device_model.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb_device/testing/running_host.hpp>
#include <vtr/usb_device/testing/wire.hpp>

namespace vtr::pico2::testing {

// The board's end: the controller, and the cable, whose time is the board's.
class sim_usb {
public:
  // The board lets time pass with each access, and the model none by itself.
  sim_usb() {
    model.on(cable);
    model.read_cycles = model.write_cycles = 0;
  }

  rp2350::testing::usb_device_model model{};
  usb_device::testing::wire cable{model};
  unsigned unclocked = 0; // accesses while clk_usb did not run at 48 MHz

  // For sim_pico: the time is `ns` now.
  void pass(std::int64_t ns) {
    const std::uint64_t cycles = static_cast<std::uint64_t>(ns) * 150 / 1000;
    model.computed(cycles - cycles_);
    cycles_ = cycles;
    cable.pass(static_cast<std::uint64_t>(ns) * 48 / 1000 - cable.now());
  }
  // How long until something happens on the cable by itself, or -1.
  [[nodiscard]] std::int64_t until_computer() const noexcept {
    const std::uint64_t at = cable.next_at();
    return at == usb_device::testing::wire::never
               ? -1
               : static_cast<std::int64_t>((at - cable.now()) * 1000 / 48 + 1);
  }
  [[nodiscard]] unsigned faults() const noexcept {
    return unclocked + static_cast<unsigned>(model.complaints.size());
  }

private:
  std::uint64_t cycles_ = 0; // of the processor, that the model has been told
};

// The computer (above). It is made after the board, and ends before it.
class sim_computer : public usb_device::testing::running_host {
public:
  explicit sim_computer(sim_usb& at) : running_host(at.cable), at_(&at) {}

  // For the script, with running_host's functions.
  [[nodiscard]] auto wait(time::duration much) { return idle(ticks_of(much)); }
  // A terminal is started: it sets DTR. close(): it ends.
  task<bool> open() { return line(3); }
  task<bool> close() { return line(0); }
  // What it reads in this time. It asks again so long after an answer that there is nothing.
  task<std::string> read(time::duration much, time::duration again = time::microseconds(250)) {
    using usb_device::testing::answer;
    std::string got;
    const std::uint64_t end = at_->cable.now() + ticks_of(much);
    while (at_->cable.now() < end) {
      const auto one = co_await in(2);
      if (one.what == answer::data)
        for (const std::byte b : one.data.view())
          got.push_back(static_cast<char>(b));
      else
        co_await wait(again);
    }
    co_return got;
  }

  // Somebody types, or a program sends: up to 64 characters in one packet, and it waits while the
  // board takes none. False: that took longer than `longest`, and the rest is still here.
  task<bool> type(std::string what, std::size_t packet = 64,
                  time::duration longest = time::milliseconds(50)) {
    using usb_device::testing::answer;
    std::uint64_t end = at_->cable.now() + ticks_of(longest);
    for (std::size_t at = 0; at < what.size();) {
      const auto part = std::string_view(what).substr(at, packet);
      const answer said = co_await out(2, std::as_bytes(std::span(part)));
      if (said == answer::ack) {
        at += part.size();
        end = at_->cable.now() + ticks_of(longest);
      } else {
        if (at_->cable.now() >= end)
          co_return false;
        co_await wait(time::microseconds(250));
      }
    }
    co_return true;
  }

  // What the computer blames the board for.
  [[nodiscard]] std::string wrong() const {
    std::string all;
    for (const std::string& one : faults)
      all += one + "; ";
    for (const std::string& one : at_->model.complaints)
      all += one + "; ";
    return all;
  }

private:
  static std::uint64_t ticks_of(time::duration much) noexcept {
    return static_cast<std::uint64_t>(much.ns) * 48 / 1000;
  }
  task<bool> line(std::uint16_t value) {
    const auto got = co_await control(
        {.request_type = 0x21, .request = 0x22, .value = value, .index = 0, .length = 0});
    co_return got.end == usb_device::testing::ending::done;
  }

  sim_usb* at_;
};

} // namespace vtr::pico2::testing
