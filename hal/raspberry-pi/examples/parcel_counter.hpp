// A parcel counter: a Raspberry Pi 3 in a closed box, with a barcode scanner and a screen.
// parcel_counter.cpp runs it on a simulated Pi, and parcel_counter_pi.cpp is the image that boots.
#pragma once

#include <array>
#include <string_view>
#include <vtr/charconv/integer.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/raspberry_pi/screen.hpp>
#include <vtr/raspberry_pi/usb_port.hpp>
#include <vtr/text_grid/grid.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/any_scanner.hpp>

// guide: parcels
namespace pi = vtr::raspberry_pi;
namespace text = vtr::text_grid;

// Shows each parcel that is scanned, and which one it is since the start.
vtr::task<void> count_parcels(auto& scanner, text::grid& page, vtr::io::cancel_token stop) {
  std::array<char, 40> room;
  int parcels = 0;
  while (const auto code = co_await scanner.read_line(room, stop)) {
    page.write(vtr::charconv::digits(++parcels), {text::color::bright_green});
    page.write("  ", {});
    page.write(*code, {text::color::bright_white});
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

vtr::task<void> work(auto& computer, auto& scanner, text::grid& page, vtr::io::cancel_token stop) {
  co_await vtr::exec::when_all(
      stop, [&](auto until) { return count_parcels(scanner, page, until); },
      [&](auto until) { return watch_box(computer, page, until); });
  co_await scanner.close();
}

// Runs until `stop`, which a device does without. Throws vtr::failure, whose what() says why.
void parcel_counter(auto& computer, vtr::io::cancel_token stop = {}) {
  static pi::screen<640, 360> screen(computer); // the HDMI socket
  static pi::usb_port usb(computer);
  static vtr::paged_buffer_pool<> buffers{2048};
  static vtr::usb::any_scanner scanner(usb, computer.time(), buffers); // in any USB socket
  static std::array<text::cell, screen.cells> cells;

  screen.start();
  usb.start();
  scanner.start();
  static text::grid page(screen.view(), cells);
  computer.run(work(computer, scanner, page, stop));
}
// guide: end
