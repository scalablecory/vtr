// A display for a scale: a Raspberry Pi 3 with a scale at its serial port and a screen.
// scale_display.cpp runs it on a simulated Pi, and scale_display_pi.cpp is the image that boots.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/charconv/integer.hpp>
#include <vtr/charconv/text.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/raspberry_pi/serial_port.hpp>
#include <vtr/raspberry_pi/text_screen.hpp>
#include <vtr/text_grid/grid.hpp>
#include <vtr/time/time.hpp>

// guide: scale
namespace pi = vtr::raspberry_pi;
namespace text = vtr::text_grid;
using vtr::time::seconds;

// This scale sends its weight each second. When it has not for so long, nobody knows the weight.
constexpr vtr::time::duration longest_silence = seconds(3);

// Whether it is a number with its unit, "12.50 kg". The scale has other lines too, as "ERR".
bool is_weight(std::string_view line) {
  constexpr std::string_view unit = " kg";
  return line.ends_with(unit) && line.size() > unit.size() &&
         line.find_first_not_of("0123456789.") == line.size() - unit.size();
}

auto no_weight_for(std::int64_t seconds) {
  return vtr::charconv::text<40>([&](std::span<char, 40> out) {
    char* end = std::ranges::copy(std::string_view("No weight for "), out.data()).out;
    end = std::ranges::copy(vtr::charconv::digits(seconds).view(), end).out;
    end = std::ranges::copy(std::string_view(" s"), end).out;
    return static_cast<std::size_t>(end - out.data());
  });
}

// Shows each weight that the scale sends in the top line, and says in `last` when it came.
vtr::task<void> show_weights(auto& computer, auto& scale, text::grid& page,
                             vtr::time::instant& last, vtr::io::cancel_token stop) {
  std::array<char, 32> room;
  while (const auto line = co_await scale.read_line(room, stop)) {
    if (!is_weight(*line))
      continue;
    last = computer.time().now();
    page.status(*line, {text::color::bright_white, text::color::blue});
    page.paint();
  }
}

// Takes a weight off the screen that is not true any more, and tells of a cable that is bad.
vtr::task<void> watch_scale(auto& computer, auto& scale, text::grid& page,
                            const vtr::time::instant& last, vtr::io::cancel_token stop) {
  std::uint64_t known = 0;
  while (co_await computer.time().sleep_for(seconds(1), stop)) {
    const auto silent = computer.time().now() - last;
    if (silent >= longest_silence)
      page.status(no_weight_for(silent.ns / seconds(1).ns),
                  {text::color::bright_white, text::color::red});
    const auto& lines = scale.stats();
    if (const auto bad = lines.damaged + lines.unfinished + lines.lost; bad != known) {
      known = bad;
      page.write("Is the cable loose? Bad lines so far: ", {text::color::bright_red});
      page.write(vtr::charconv::digits(bad), {text::color::bright_red});
      page.end_line();
    }
    page.paint();
  }
}

vtr::task<void> weigh(auto& computer, auto& scale, text::grid& page, vtr::io::cancel_token stop) {
  vtr::time::instant last = computer.time().now();
  co_await vtr::exec::when_all(
      stop, [&](auto until) { return show_weights(computer, scale, page, last, until); },
      [&](auto until) { return watch_scale(computer, scale, page, last, until); });
}

// Runs until `stop`, which a device does without. Throws vtr::failure when it cannot start.
void scale_display(auto& computer, vtr::io::cancel_token stop = {}) {
  static pi::text_screen<640, 360> screen(computer); // at the HDMI socket
  static pi::serial_port scale(computer, 9600);      // at pin 10 of the header

  screen.start();
  scale.start({.silence = longest_silence}); // after one, the first line may be the rest of another
  computer.run(weigh(computer, scale, screen.page(), stop));
}
// guide: end
