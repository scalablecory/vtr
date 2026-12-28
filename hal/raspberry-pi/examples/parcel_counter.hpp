// A parcel counter: a Raspberry Pi 3 in a closed box, with a barcode scanner and a screen.
// parcel_counter.cpp runs it on a simulated Pi, and parcel_counter_pi.cpp is the image that boots.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <string_view>
#include <vtr/charconv/integer.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/raspberry_pi/text_screen.hpp>
#include <vtr/raspberry_pi/usb_port.hpp>
#include <vtr/text_grid/grid.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/any_scanner.hpp>

// guide: parcels
namespace pi = vtr::raspberry_pi;
namespace text = vtr::text_grid;

// The parcels so far, and the codes of the last thousand of them.
struct parcel_list {
  using code = std::array<char, 48>; // the longest on a parcel, and zeros behind a shorter one
  std::array<code, 1000> last{};
  std::size_t count = 0;
};

// Shows each parcel that is scanned with its number. One that is on the list already is not
// counted again, so whoever is asked to scan again never has to remember what was counted.
vtr::task<void> count_parcels(auto& scanner, text::grid& page, parcel_list& list,
                              vtr::io::cancel_token stop) {
  for (;;) {
    parcel_list::code room{};
    const auto code = co_await scanner.read_line(room, stop);
    if (!code)
      break;
    if (!code->good()) {
      page.write("Please scan the last parcels again: ", {text::color::bright_red});
      page.write(describe(code->why()), {text::color::bright_red});
    } else if (std::ranges::contains(list.last, room)) {
      page.write(code->text(), {text::color::bright_white});
      page.write(" is on the list already", {});
    } else {
      list.last[list.count++ % list.last.size()] = room;
      page.write(vtr::charconv::digits(list.count), {text::color::bright_green});
      page.write("  ", {});
      page.write(code->text(), {text::color::bright_white});
    }
    page.end_line();
    page.paint();
  }
}

// The heat of the processor in the top line, on red while the power supply is too weak.
vtr::task<void> watch_box(auto& computer, text::grid& page, vtr::io::cancel_token stop) {
  do {
    const auto heat = co_await computer.temperature();
    const auto supply = co_await computer.power_supply();
    page.status(heat.known() ? std::string_view(heat.text()) : "The heat is not known.",
                {text::color::bright_white, supply.weak() ? text::color::red : text::color::blue});
    page.paint();
  } while (co_await computer.time().sleep_for(vtr::time::seconds(5), stop));
}

vtr::task<void> work(auto& computer, auto& scanner, text::grid& page, parcel_list& list,
                     vtr::io::cancel_token stop) {
  try {
    co_await vtr::exec::when_all(
        stop, [&](auto until) { return count_parcels(scanner, page, list, until); },
        [&](auto until) { return watch_box(computer, page, until); });
  } catch (const vtr::failure& failed) {
    page.status(failed.what(), {text::color::bright_white, text::color::red});
    page.paint();
  }
  // After a failure it stays on the screen, for the person at the box: at the program's end the Pi
  // switches off.
  co_await computer.time().sleep_until(vtr::time::instant::max(), stop);
  co_await scanner.close();
}

// Runs until `stop`, which a device does without. Throws vtr::failure when it cannot start.
void parcel_counter(auto& computer, vtr::io::cancel_token stop = {}) {
  static pi::text_screen<640, 360> screen(computer); // at the HDMI socket
  static pi::usb_port usb(computer);
  static vtr::usb::any_scanner scanner(usb, computer.time()); // in any USB socket
  static parcel_list list;

  screen.start();
  usb.start();
  scanner.start();
  computer.run(work(computer, scanner, screen.page(), list, stop));
}
// guide: end
