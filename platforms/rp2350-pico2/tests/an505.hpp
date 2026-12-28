// QEMU's mps2-an505 for the images that try a Pico 2 program's start-up and runtime there: its
// serial port as the part of a computer that takes text, and its timer 0, which counts down
// 20,000,000 times a second. The end of a panic's line ends QEMU, before the lamp's registers,
// which that board does not have.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vtr/cortex_m/cortex_m.hpp>
#include <vtr/pico2/text_sink.hpp>

namespace an505 {

inline volatile std::uint32_t& at(std::uintptr_t address) noexcept {
  return *reinterpret_cast<volatile std::uint32_t*>(address);
}

// The serial port (a CMSDK UART).
inline constexpr std::uintptr_t uart = 0x50200000;
inline void to_uart(const char* text, std::size_t size) noexcept {
  static char line[12];
  static std::size_t column = 0;
  for (std::size_t n = 0; n < size; ++n) {
    while ((at(uart + 4) & 1u) != 0) { // the transmit buffer is full
    }
    at(uart) = static_cast<unsigned char>(text[n]);
    if (column < sizeof line)
      line[column] = text[n];
    ++column;
    if (text[n] == '\n') {
      if (column > 10 && std::memcmp(line, "vtr panic:", 10) == 0)
        vtr::cortex_m::semihosting_exit(35);
      column = 0;
    }
  }
}
// Made by a static constructor of the image.
struct text_part {
  text_part() noexcept {
    at(uart + 0x10) = 173; // the divider of its clock
    at(uart + 8) = 1;      // transmit
    vtr::pico2::console = to_uart;
  }
};

// Whether a return from app_main is a success, and ends QEMU.
inline constinit bool end_is_good = false;

// Timer 0 (a CMSDK timer): control, value, reload, and its interrupt's state.
inline constexpr std::uintptr_t timer = 0x50000000;
inline constexpr std::uintptr_t timer_value = timer + 4, timer_reload = timer + 8,
                                timer_raised = timer + 0xc;

} // namespace an505

// What src/board.cpp does with a Pico 2, which this board is not: it is said instead. One
// translation unit of an image includes this header.
extern "C" void vtr_pico2_rest() noexcept {
  an505::to_uart("pins at rest\n", 13);
  if (an505::end_is_good)
    vtr::cortex_m::semihosting_exit(33);
}
