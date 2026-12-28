// A display for a scale: a Raspberry Pi 3 with a scale at its serial port and a screen.
// scale_display.cpp runs it on a simulated Pi, and scale_display_pi.cpp is the image that boots.
#pragma once

#include <array>
#include <cstdint>
#include <vtr/charconv/integer.hpp>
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

// Shows each weight that the scale sends.
vtr::task<void> show_weights(auto& scale, text::grid& page, vtr::io::cancel_token stop) {
  std::array<char, 32> room;
  while (const auto weight = co_await scale.read_line(room, stop)) {
    page.write(*weight, {text::color::bright_white});
    page.end_line();
    page.paint();
  }
}

// Tells of lines that came damaged, for whoever plugged the scale in.
vtr::task<void> watch_cable(auto& computer, auto& scale, text::grid& page,
                            vtr::io::cancel_token stop) {
  std::uint64_t known = 0;
  while (co_await computer.time().sleep_for(vtr::time::seconds(5), stop)) {
    if (scale.stats().dropped() == known)
      continue;
    known = scale.stats().dropped();
    page.write("Is the cable loose? Bad lines so far: ", {text::color::bright_red});
    page.write(vtr::charconv::digits(known), {text::color::bright_red});
    page.end_line();
    page.paint();
  }
}

vtr::task<void> weigh(auto& computer, auto& scale, text::grid& page, vtr::io::cancel_token stop) {
  co_await vtr::exec::when_all(
      stop, [&](auto until) { return show_weights(scale, page, until); },
      [&](auto until) { return watch_cable(computer, scale, page, until); });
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
