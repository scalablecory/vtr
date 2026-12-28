// QEMU's mps2-an505 for the images that try a Pico 2 program's start-up and runtime there: its
// serial port as the part of a computer that takes text, and its timer 0, which counts down
// 20,000,000 times a second. The end of a panic's line ends QEMU, before the lamp's registers,
// which that board does not have.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vtr/cortex_m/cortex_m.hpp>
#include <vtr/pico2/rest.hpp>
#include <vtr/pico2/text_sink.hpp>

namespace an505 {

inline volatile std::uint32_t& at(std::uintptr_t address) noexcept {
  return *reinterpret_cast<volatile std::uint32_t*>(address);
}

// Whether the line of a panic ends QEMU. Without it the handler goes on to the lamp (below), which
// is reached only in an image that links src/serving.cpp.
inline constinit bool panic_is_the_end = true;

// The serial port (a CMSDK UART).
inline constexpr std::uintptr_t uart = 0x50200000;
inline void uart_on() noexcept {
  at(uart + 0x10) = 173; // the divider of its clock
  at(uart + 8) = 1;      // transmit
}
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
      if (panic_is_the_end && column > 10 && std::memcmp(line, "vtr panic:", 10) == 0)
        vtr::cortex_m::semihosting_exit(35);
      column = 0;
    }
  }
}
// Made by a static constructor of the image.
struct text_part {
  text_part() noexcept {
    uart_on();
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

extern "C" {
extern std::uint32_t __data_start[], __data_end[], __bss_start[], __bss_end[]; // link.ld
extern std::uint32_t __stack_bottom[];
}

namespace an505 {
// At the stack's far end, which no variable's first value overwrites.
inline constexpr std::uint32_t begun_mark = 0x600df00d;
[[nodiscard]] inline bool begun() noexcept {
  return *const_cast<const volatile std::uint32_t*>(__stack_bottom) == begun_mark;
}
} // namespace an505

// What src/board.cpp does with a Pico 2, which this board is not. One translation unit of an
// image includes this header.
//
// This one does what an earlier program's DMA might until it is stopped: it writes over every
// variable. A start-up that has given them their first values before is found out by that.
extern "C" void vtr_pico2_begin() noexcept {
  for (volatile std::uint32_t* word = __data_start; word < __data_end; word = word + 1)
    *word = 0xdeadbeef;
  for (volatile std::uint32_t* word = __bss_start; word < __bss_end; word = word + 1)
    *word = 0xdeadbeef;
  *const_cast<volatile std::uint32_t*>(__stack_bottom) = an505::begun_mark;
#if defined(VTR_CASE_early) || defined(VTR_CASE_early_served)
  asm volatile("udf #0"); // a fault while every variable is wrong
#endif
}
// This one is said instead.
extern "C" [[gnu::weak, gnu::alias("vtr_pico2_pins_rest")]] void vtr_pico2_rest() noexcept;
extern "C" void vtr_pico2_pins_rest() noexcept {
#if defined(VTR_CASE_early)
  // What the real one and the text after it read has its first value.
  vtr::cortex_m::semihosting_exit(
      vtr::pico2::console == nullptr && vtr::pico2::detail::resting == nullptr ? 33 : 35);
#endif
#if !defined(VTR_CASE_early_served) // whose variables hold anything yet
  an505::to_uart("pins at rest\n", 13);
  if (an505::end_is_good)
    vtr::cortex_m::semihosting_exit(33);
#endif
}
// The lamp of a panic, as src/serving.cpp has it: some turns of its loop, and QEMU ends.
extern "C" [[noreturn]] void vtr_pico2_lamp(void (*meanwhile)() noexcept) noexcept {
  for (unsigned n = 0; n < 3; ++n)
    meanwhile();
  an505::uart_on();
  an505::panic_is_the_end = false;
  an505::to_uart("\nthe lamp goes on\n", 18);
  vtr::cortex_m::semihosting_exit(33);
}
