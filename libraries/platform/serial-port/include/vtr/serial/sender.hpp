// For those who write the driver of a UART: what serial::port's write() and ask() (port.hpp) need
// of it, beside the receiver's three functions (receiver.hpp). Most drivers have them already:
//
//   struct my_uart {
//     bool room() noexcept;       // whether the UART takes a character now
//     void send(char c) noexcept; // gives it one, after room() said yes
//     bool drained() noexcept;    // whether the last character has left the pin, stop bit and all
//   };
//
// None of them waits, and none needs an interrupt: the port knows from baud() when to look again.
//
// THE PORT IS THE UART'S ONLY USER: nobody else sends over it while the port is there, a log
// neither. Between the port's texts a stranger's characters would lie in the middle of a line, and
// a write waits for them too. What the UART held before the port came may still be in it: a UART
// that holds more than 128 characters is taken for one that stands still while it sends them.
//
// drained() is not "the UART's memory is empty": the last character is on the wire then, and a
// program that sets the baud rate anew, or switches the power off, would cut it. Each may be asked
// while characters come in, and what it learns of those that were lost is told by take().
#pragma once

#include <concepts>
#include <cstdint>
#include <vtr/core/failure.hpp>
#include <vtr/time/time.hpp>

namespace vtr::serial {

// A UART's sending side, as above.
template <class U>
concept sender = requires(U& uart, char c) {
  { uart.room() } noexcept -> std::same_as<bool>;
  { uart.send(c) } noexcept -> std::same_as<void>;
  { uart.drained() } noexcept -> std::same_as<bool>;
};

// Why a write() did not end well.
enum class write_error : std::uint8_t {
  stands_still, // the UART sends nothing: its clock is off, or its line is held
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(write_error) noexcept {
  return "the serial port sends nothing";
}
constexpr vtr::errc to_errc(write_error) noexcept { return vtr::errc::timed_out; }
inline constexpr vtr::error_domain write_error_domain{
    "serial port",
    [](std::uint16_t why) noexcept { return describe(static_cast<write_error>(why)); }};
constexpr const vtr::error_domain& domain_of(write_error) noexcept { return write_error_domain; }

// Why an ask() did not ask.
enum class ask_error : std::uint8_t {
  never_quiet, // characters or noise came all the time: a device that sends by itself, or a bad
               // wire
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(ask_error) noexcept {
  return "something sends on the serial port all the time";
}
constexpr vtr::errc to_errc(ask_error) noexcept { return vtr::errc::timed_out; }
inline constexpr vtr::error_domain ask_error_domain{
    "serial question",
    [](std::uint16_t why) noexcept { return describe(static_cast<ask_error>(why)); }};
constexpr const vtr::error_domain& domain_of(ask_error) noexcept { return ask_error_domain; }

// How long `characters` take on the wire at `baud`, each of eleven bits. For a rate of 0, which is
// one that nobody knows, it is that of 300 baud.
[[nodiscard]] constexpr time::duration sending_time(std::uint32_t baud,
                                                    std::int64_t characters) noexcept {
  return time::nanoseconds(characters * 11 * 1'000'000'000 /
                           static_cast<std::int64_t>(baud == 0 ? 300 : baud));
}

} // namespace vtr::serial
