// For those who write the driver of a UART: what serial::port (port.hpp) needs of it to give a
// program whole lines (decision 0273). Three functions:
//
//   struct my_receiver {
//     // The baud rate that it was set to, from which the port knows how long the characters of a
//     // line may lie apart. 0: nobody knows it.
//     std::uint32_t baud() const noexcept;
//     // The interrupt for characters that have come: on, or off.
//     void listen(bool on) noexcept;
//     // The next character that has come, in their order, with what is wrong with it; or nothing.
//     std::optional<serial::character> take() noexcept;
//   };
//
// take() never waits. "Nothing" is a promise: the UART holds no character, the interrupt comes
// again for the next one, and what the UART knows of errors has been told. So a driver whose
// interrupt has to be acknowledged does that when it finds nothing, and then looks once more: a
// character that came in between would raise none.
//
// An error is told once. Many UARTs keep a flag for one, beside the characters, that does not say
// where it happened. Such an error is told when the UART is empty and before "nothing", as a
// character that has no value and no place (`placed` is false): it lies somewhere in what was taken
// since the last "nothing". The port trusts none of that, nor the rest of the line that is on its
// way. Each of these is a wrong line that looks right:
//
// - a flag that is not told;
// - one that is told while the characters that it is about still wait in the UART;
// - a character that waited in the UART and is thrown away by the setting of the baud rate: the
//   rest of its line may come much later. That is to be told as `lost` too;
// - a flag that was set while nobody listened, and that listen() or the setting of the baud rate
//   clears together with an old interrupt. It is to be read first, and told.
//
// Until listen(true) it does not interrupt, also not once its baud rate is set.
//
// arm::pl011::receiver, bcm2835::mini_uart_receiver and cadence::uart_receiver are three.
#pragma once

#include <concepts>
#include <cstdint>
#include <optional>

namespace vtr::serial {

// What is wrong with a character, or with the line at its place.
enum class flaw : std::uint8_t {
  none,
  damaged,    // its stop bit or its parity is wrong
  line_break, // the line was held low for longer than a character; `value` is nothing
  lost,       // characters came that the UART had no room for; `value` is one that has come if
              // `placed`, and the gap is before it
};

// One character from a UART.
struct character {
  char value = 0;
  flaw what = flaw::none;
  bool placed =
      true; // false: `value` is nothing, and the flaw is anywhere since the last "nothing"
};

// A UART's receiving side, as above.
template <class U>
concept receiver = requires(U& uart, const U& same, bool on) {
  { same.baud() } noexcept -> std::same_as<std::uint32_t>;
  { uart.listen(on) } noexcept -> std::same_as<void>;
  { uart.take() } noexcept -> std::same_as<std::optional<character>>;
};

} // namespace vtr::serial
