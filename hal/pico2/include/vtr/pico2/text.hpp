// Where a Pico 2's text goes: `text<0>` sends it out of GPIO 0, at 115,200 baud, eight data
// bits, no parity, one stop bit (decision 0276).
//
//   static pico::computer computer(pico::text<0>);
//   auto [text] = computer.start();
//   pico::say("ready");                      // or vtr::platform::print("%d degrees\n", n)
//
// To read it on a PC, take an adapter from USB to a serial port of 3.3 V, and connect its RX to
// the pin and its ground to the board's. Without an adapter, take `usb_text` (usb_text.hpp): the
// cable that powers the board shows it.
//
// It starts before the other parts of the list, wherever it stands in it. So a panic is said in
// words too, and also that another part did not start. The first five of start_error come before
// it, and show in the lamp's blinks alone.
//
// It holds the core while the text is longer than what the chip keeps, 32 characters: 87
// microseconds for each one more, about 4 ms for a line of 80.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/arm/pl011.hpp>
#include <vtr/pico2/basic_computer.hpp>
#include <vtr/pico2/parts.hpp>
#include <vtr/pico2/pins.hpp>
#include <vtr/pico2/start_error.hpp>
#include <vtr/pico2/text_sink.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/rp2350.hpp>

namespace vtr::pico2 {

inline constexpr std::uint32_t text_baud = 115'200;
static_assert(arm::pl011::baud_divisor(processor_hz, text_baud).has_value());

// The type of `text<0>`.
template <unsigned Pin>
struct text_t : wiring {
  static_assert(Pin % 2 == 0, "text goes out of an even GPIO");
  static constexpr bool second = (Pin + 4) / 8 % 2 == 1; // UART1
  static constexpr std::uint64_t pins = pin_bit<Pin>();
  static constexpr std::uint32_t blocks =
      rp2350::reset_bit(second ? rp2350::block_reset::uart1 : rp2350::block_reset::uart0);
  static constexpr bool speaks = true;

  // What start() gives for it. A program needs only that it is there.
  template <class Chip>
  class part {
  public:
    explicit part(const Chip& chip) noexcept : chip_(chip) {}
    part(const part&) = delete;
    part& operator=(const part&) = delete;
    // The end of the computer, and not stop(): what a failed start throws is still said.
    ~part() { hush(); }

    // For the computer only (parts.hpp). A start that is tried again resets the UART: what was said
    // after the last one goes out first, some 3 ms at the most.
    void first() noexcept {
      if (speaking == this) {
        auto uart = port();
        for (unsigned polls = 4 * arm::pl011::max_polls; polls != 0 && !uart.drained(); --polls) {
        }
      }
      hush();
    }
    void start(auto&) noexcept {
      (void)port().open(processor_hz, text_baud); // the rate is checked above
      rp2350::pad_config pad;
      pad.pull_mode = rp2350::pull::none;
      pad.input = false;
      // Every fourth pin has a UART's TX as its second function, those between as the eleventh.
      (void)detail::gpio_of(chip_).configure(
          Pin, Pin % 4 == 0 ? rp2350::function::uart : rp2350::function::uart_aux, pad);
      speaking = this;
      console = &write;
    }
    static bool poll() noexcept { return false; }
    static void stop() noexcept {}

  private:
    void hush() noexcept {
      if (speaking == this) {
        speaking = nullptr;
        console = nullptr;
      }
    }
    auto port() noexcept {
      return arm::pl011::uart(chip_.at(second ? rp2350::base::uart1 : rp2350::base::uart0));
    }
    // The text_sink. A terminal wants a carriage return with each new line.
    static void write(const char* text, std::size_t size) noexcept {
      auto to = speaking->port();
      for (const char* const end = text + size; text != end; ++text)
        if ((*text == '\n' && !to.put('\r')) || !to.put(*text))
          return; // the UART does not move
    }
    static inline constinit part* speaking = nullptr;
    [[no_unique_address]] Chip chip_;
  };
};
template <unsigned Pin>
inline constexpr text_t<Pin> text{};

} // namespace vtr::pico2
