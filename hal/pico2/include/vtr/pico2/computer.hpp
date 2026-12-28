// For those who write a program for a Raspberry Pi Pico 2: the whole board as one object, which
// is given the list of all that the program uses (decision 0276):
//
//   static pico::computer computer(pico::led);
//   auto [lamp] = computer.start();
//   computer.run(blink(computer.time(), lamp));
//
//   led, output<17>, output<17, high>     pins.hpp    a pin that the program drives
//   input<4>, input<4, pull::none>        input.hpp   one that it looks at or waits for
//   i2c<2, 3>, i2c<2, 3, 100'000>         i2c.hpp     a bus with SDA and SCL, for chips
//   spi<18, 19, 16, 17>                   spi.hpp     one with SCK, MOSI, MISO and chip selects
//   pwm<16>, pwm<16, inverted>            pwm.hpp     a pin that switches by itself: speed, light
//   adc<26>, temperature                  adc.hpp     a voltage in volts, and the chip's warmth
//   i2s_out<20, 18>                       i2s.hpp     sound, for an amplifier with three wires
//   watchdog                              watchdog.hpp  starts the board anew when a task hangs
//   usb_text                              usb_text.hpp  where `say` and `print` go: the USB cable
//   text<0>                               text.hpp    or a pin, for a serial adapter
//
// The names come in the order of the list. A pin that is in the list twice, or that cannot do
// what it is named for, does not compile.
//
// `start()` brings up the clocks (150 MHz from the board's crystal), the timer and each part, and
// throws a vtr::failure that says what did not start. One that nobody catches ends in a panic,
// which the board's lamp shows (panic_lamp.hpp).
//
// `run` sleeps while nothing is to be done. All interrupts stay masked, in the whole program:
// the program has no handler, and must not unmask them.
//
// The computer is static, as above: its parts are used by reference, and live as long as it.
//
// **It has not run on a board yet.** Its tests run it on a simulated Pico 2, made of register
// models that were written from the RP2350's datasheet (testing/sim_pico.hpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/pico2/adc.hpp>
#include <vtr/pico2/basic_computer.hpp>
#include <vtr/pico2/i2c.hpp>
#include <vtr/pico2/i2s.hpp>
#include <vtr/pico2/input.hpp>
#include <vtr/pico2/last_words.hpp>
#include <vtr/pico2/parts.hpp>
#include <vtr/pico2/pins.hpp>
#include <vtr/pico2/pwm.hpp>
#include <vtr/pico2/spi.hpp>
#include <vtr/pico2/text.hpp>
#include <vtr/pico2/usb_text.hpp>
#include <vtr/pico2/watchdog.hpp>
#include <vtr/regs/regs.hpp>

#if defined(__arm__)
// platforms/rp2350-pico2/src/serving.cpp: an image has it only when a part of its list goes on
// after the program's end.
extern "C" {
extern vtr::pico2::last_words vtr_pico2_last_words;
extern const vtr::pico2::after_end* vtr_pico2_after_end;
std::uint32_t vtr_pico2_build() noexcept; // a number that another build of the program has not
}
#endif

namespace vtr::pico2 {

// The chip that the program runs on: its registers, and how its processor waits.
struct mapped_chip : rp2350::mapped_chip {
  // The DMA has the processor's addresses.
  static std::uint32_t dma_address(const void* memory, std::size_t) noexcept {
    return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(memory));
  }
#if defined(__arm__)
  static void mask_interrupts() noexcept { asm volatile("cpsid i" ::: "memory"); }
  // An enabled interrupt that is pending ends it, although it is masked. The barrier: what was
  // written to a block has arrived before the core stops.
  static void sleep() noexcept { asm volatile("dsb\n\twfi" ::: "memory"); }
  static last_words& words() noexcept { return vtr_pico2_last_words; }
  static void go_on_after_end(const after_end* what) noexcept { vtr_pico2_after_end = what; }
  static std::uint32_t build() noexcept { return vtr_pico2_build(); }
#else // compiled on a development machine, where it does not run
  static void mask_interrupts() noexcept {}
  static void sleep() noexcept {}
  static last_words& words() noexcept {
    static last_words none{};
    return none;
  }
  static void go_on_after_end(const after_end*) noexcept {}
  static std::uint32_t build() noexcept { return 0; }
#endif
};

// The header comment, and basic_computer.hpp for each call.
template <class... Wires>
class computer : public basic_computer<mapped_chip, Wires...> {
public:
  explicit computer(Wires... wires) noexcept
      : basic_computer<mapped_chip, Wires...>(mapped_chip{}, wires...) {}
  explicit computer(parts<Wires...> list) noexcept
      : basic_computer<mapped_chip, Wires...>(mapped_chip{}, list) {}
};
template <class... Wires>
computer(parts<Wires...>) -> computer<Wires...>;

} // namespace vtr::pico2
