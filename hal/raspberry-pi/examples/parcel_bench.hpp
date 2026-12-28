// The bench of the parcel counter: a simulated Raspberry Pi 3B with a barcode scanner in one of its
// sockets, and somebody who reads its screen. Time is simulated.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/io/cancel.hpp>
#include <vtr/raspberry_pi/testing/sim_pi.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/text_grid/font_8x16.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>

class parcel_bench {
public:
  vtr::sim::world world{};
  vtr::raspberry_pi::testing::sim_pi<vtr::sim::world> chip{world};
  vtr::usb::testing::hub_model hub{5};
  vtr::usb::testing::keyboard_model scanner{vtr::usb::speed::low};
  vtr::io::cancel_source stop{};

  parcel_bench() {
    hub.speed = vtr::usb::speed::high;
    hub.plug(2, &scanner);
    chip.usb.attach(&hub);
  }
  // `later` from now.
  void after(vtr::time::duration later, std::function<void()> happens) {
    world.after(later, std::move(happens));
  }
  // Somebody scans a code of digits: the scanner types it and presses Enter.
  void scan(std::string_view digits) {
    for (const char digit : digits)
      scanner.type(static_cast<std::uint8_t>(digit == '0' ? 0x27 : 0x1e + (digit - '1')));
    scanner.type(0x28);
  }
  // What a person reads in a line of the screen; "?" for what is no letter.
  [[nodiscard]] std::string line(std::size_t row) const {
    std::string read;
    for (std::size_t column = 0; column < columns; ++column)
      read += letter(row, column);
    read.erase(read.find_last_not_of(' ') + 1);
    return read;
  }
  // The colors behind it: red, green and blue.
  [[nodiscard]] std::array<unsigned, 3> paper(std::size_t row) const {
    const std::uint32_t dot = dot_at(0, row * font::height);
    return {dot & 0xff, (dot >> 8) & 0xff, (dot >> 16) & 0xff};
  }

private:
  static constexpr std::size_t columns = 640 / vtr::text_grid::font_8x16::width;
  struct font {
    static constexpr std::size_t height = vtr::text_grid::font_8x16::height;
  };

  [[nodiscard]] std::uint32_t dot_at(std::size_t x, std::size_t y) const {
    std::uint32_t dot = 0;
    std::memcpy(&dot, chip.picture().data() + y * chip.firmware.pitch() + x * sizeof dot,
                sizeof dot);
    return dot;
  }
  [[nodiscard]] std::string letter(std::size_t row, std::size_t column) const {
    namespace glyphs = vtr::text_grid::font_8x16;
    std::array<std::uint8_t, glyphs::height> seen{};
    for (std::size_t y = 0; y < glyphs::height; ++y)
      for (std::size_t x = 0; x < glyphs::width; ++x)
        if (dot_at(column * glyphs::width + x, row * glyphs::height + y) !=
            dot_at(0, row * glyphs::height))
          seen[y] = static_cast<std::uint8_t>(seen[y] | (0x80u >> x));
    for (std::size_t n = 0; n < glyphs::glyph_count; ++n)
      if (glyphs::glyphs[n] == seen) {
        const char32_t code = glyphs::code_points[n];
        if (code < 0x80)
          return {static_cast<char>(code)};
        if (code < 0x800)
          return {static_cast<char>(0xc0 | (code >> 6)), static_cast<char>(0x80 | (code & 0x3f))};
      }
    return "?";
  }
};
