// A packing table: a Raspberry Pi 3 with a barcode scanner, a screen, and a scale that is asked for
// its weight at each parcel. parcel_scale.cpp runs it on a simulated Pi.
#pragma once

#include <algorithm>
#include <array>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/raspberry_pi/serial_port.hpp>
#include <vtr/raspberry_pi/text_screen.hpp>
#include <vtr/raspberry_pi/usb_port.hpp>
#include <vtr/text_grid/grid.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/any_scanner.hpp>

// guide: ask
namespace pi = vtr::raspberry_pi;
namespace text = vtr::text_grid;
using vtr::time::seconds;

// This scale is asked with an S. It answers "S S      12.50 kg" when the parcel lies still, and
// "S I" when it does not. Look into the book of yours: many speak this way, and not all.
std::string_view weight_in(std::string_view answer) {
  if (!answer.starts_with("S S "))
    return {};
  answer.remove_prefix(4);
  return answer.substr(std::min(answer.find_first_not_of(' '), answer.size()));
}

// A parcel is scanned, the scale is asked, and the screen has both in a line.
vtr::task<void> weigh_parcels(auto& scanner, auto& scale, text::grid& page,
                              vtr::io::cancel_token stop) {
  std::array<char, 48> code_room;
  std::array<char, 48> answer_room;
  while (const auto code = co_await scanner.read_line(code_room, stop)) {
    if (!code->good()) {
      page.write("Please scan the last parcel again.", {text::color::bright_red});
    } else {
      const auto answer = co_await scale.ask("S\r\n", answer_room, seconds(2));
      const std::string_view weight = answer ? weight_in(*answer) : std::string_view{};
      page.write(code->text(), {text::color::bright_white});
      page.write("  ", {});
      if (!weight.empty())
        page.write(weight, {text::color::bright_green});
      else
        page.write(answer ? "No weight yet. Scan it once more." : "The scale does not answer.",
                   {text::color::bright_red});
    }
    page.end_line();
    page.paint();
  }
}

vtr::task<void> pack(auto& computer, auto& scanner, auto& scale, text::grid& page,
                     vtr::io::cancel_token stop) {
  try {
    co_await weigh_parcels(scanner, scale, page, stop);
  } catch (const vtr::failure& failed) { // "the serial port sends nothing", say
    page.status(failed.what(), {text::color::bright_white, text::color::red});
    page.paint();
  }
  co_await computer.time().sleep_until(vtr::time::instant::max(), stop); // it stays on the screen
  co_await scanner.close();
}

// Runs until `stop`, which a device does without. Throws vtr::failure when it cannot start.
void packing_table(auto& computer, vtr::io::cancel_token stop = {}) {
  static pi::text_screen<640, 360> screen(computer); // at the HDMI socket
  static pi::usb_port usb(computer);
  static vtr::usb::any_scanner scanner(usb, computer.time()); // in any USB socket
  static pi::serial_port scale(computer, 9600);               // at pins 8 and 10 of the header

  screen.start();
  usb.start();
  scanner.start();
  scale.start();
  computer.run(pack(computer, scanner, scale, screen.page(), stop));
}
// guide: end
