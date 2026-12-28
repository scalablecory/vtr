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

// This scale sends its weight each second. When none was shown for so long, nobody knows it.
constexpr vtr::time::duration longest_silence = seconds(4);

struct scale_state {
  vtr::time::instant shown;                   // when a weight was last shown
  std::array<std::array<char, 80>, 2> room{}; // for the last line, and the one before it
  std::string_view refused{};                 // the last line, when it was not shown
};

// Whether it is a number with its unit, "12.50 kg" or "-0.05 kg". The scale has other lines too.
bool is_weight(std::string_view line) {
  constexpr std::string_view unit = " kg";
  if (line.starts_with('-') || line.starts_with('+'))
    line.remove_prefix(1);
  return line.ends_with(unit) && line.size() > unit.size() &&
         line.find_first_not_of("0123456789.") == line.size() - unit.size();
}

// "No weight for 5 s. The scale says: ERR"
auto no_weight(std::int64_t seconds, std::string_view refused) {
  return vtr::charconv::text<160>([&](std::span<char, 160> out) {
    char* end = out.data();
    const auto add = [&end](std::string_view part) { end = std::ranges::copy(part, end).out; };
    add("No weight for ");
    add(vtr::charconv::digits(seconds).view());
    add(refused.empty() ? " s" : " s. The scale says: ");
    add(refused);
    return static_cast<std::size_t>(end - out.data());
  });
}

// Shows a weight in the top line when the scale has sent it twice in a row. "2.50 kg" may be the
// rest of "12.50 kg", when somebody has just put the plug in. The next line is whole again.
vtr::task<void> show_weights(auto& computer, auto& scale, text::grid& page, scale_state& state,
                             vtr::io::cancel_token stop) {
  std::string_view before;
  for (unsigned n = 0;; n ^= 1) {
    const auto line = co_await scale.read_line(state.room[n], stop);
    if (!line)
      break;
    const bool twice = *line == before;
    before = state.refused = *line;
    if (!twice || !is_weight(*line))
      continue;
    state.refused = {};
    state.shown = computer.time().now();
    page.status(*line, {text::color::bright_white, text::color::blue});
    page.paint();
  }
}

// Takes a weight off the screen that is not true any more, and tells of a cable that is bad.
vtr::task<void> watch_scale(auto& computer, auto& scale, text::grid& page, const scale_state& state,
                            vtr::io::cancel_token stop) {
  std::uint64_t known = 0;
  while (co_await computer.time().sleep_for(seconds(1), stop)) {
    const auto silent = computer.time().now() - state.shown;
    if (silent >= longest_silence)
      page.status(no_weight(silent.ns / seconds(1).ns, state.refused),
                  {text::color::bright_white, text::color::red});
    const auto& lines = scale.stats(); // the start of the program cuts one, and that is no fault
    if (const auto bad = lines.dropped() - lines.cut; bad != known) {
      known = bad;
      page.write("Is the cable loose? Bad lines so far: ", {text::color::bright_red});
      page.write(vtr::charconv::digits(bad), {text::color::bright_red});
      page.end_line();
    }
    page.paint();
  }
}

vtr::task<void> weigh(auto& computer, auto& scale, text::grid& page, vtr::io::cancel_token stop) {
  scale_state state{.shown = computer.time().now()};
  co_await vtr::exec::when_all(
      stop, [&](auto until) { return show_weights(computer, scale, page, state, until); },
      [&](auto until) { return watch_scale(computer, scale, page, state, until); });
}

// Runs until `stop`, which a device does without. Throws vtr::failure when it cannot start.
void scale_display(auto& computer, vtr::io::cancel_token stop = {}) {
  static pi::text_screen<640, 360> screen(computer); // at the HDMI socket
  static pi::serial_port scale(computer, 9600);      // at pin 10 of the header

  screen.start();
  scale.start();
  computer.run(weigh(computer, scale, screen.page(), stop));
}
// guide: end
