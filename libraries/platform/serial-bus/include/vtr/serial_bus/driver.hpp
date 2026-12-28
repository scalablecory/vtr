// What the driver of a chip is written with, in the words of its data sheet:
//
//   namespace reg {
//   inline constexpr sb::register_of<std::uint16_t> configuration{0x01}, device_id{0x0f};
//   }
//   const auto id = sb::read_register(chip, reg::device_id);  // sb::result<std::uint16_t>
//   return sb::write_register(chip, reg::configuration, 0x0220);
//
//   register_of<T, Order>   a register's number, with the type and byte order of what it holds
//   read_register           one register
//   write_register
//   read_registers          a row of registers, as bytes
//   bytes(a, b, ...)        the low eight bits of each value: a command, an address
//   write<Most>             bytes(...) and then the caller's data, in one transaction.
//                           **It copies both onto the stack**, in Most bytes and as many as
//                           bytes(...) holds: a controller takes one span
//   probe                   whether a chip answers at an address
//   when_ready              the transaction again while a busy chip refuses its address
//   wait_until              asks for a status bit until it says yes
//
// These are for I2C, but for `bytes` and `wait_until`, which serve SPI too. `chip` is any
// i2c_endpoint. Nothing is allocated, and each failure is returned as it came. Only when_ready
// repeats a transaction, and it says which ones that is safe for.
//
// Every wait has a limit, which the caller gives from the data sheet; it counts the pauses
// alone, and the time of the transactions comes on top. A pause is the `delay`'s, which may
// hold the core: see the README's hazards.
#pragma once

#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <type_traits>
#include <vtr/serial_bus/serial_bus.hpp>
#include <vtr/time/time.hpp>

namespace vtr::serial_bus {

// The low eight bits of each value, in order.
template <std::integral... Value>
[[nodiscard]] constexpr std::array<std::uint8_t, sizeof...(Value)> bytes(Value... value) noexcept {
  return {static_cast<std::uint8_t>(value)...};
}

// What one register can hold. One of 24 bits is read as three bytes, with read_registers.
template <class T>
concept register_value = std::integral<T> && !std::same_as<T, bool> &&
                         (sizeof(T) == 1 || sizeof(T) == 2 || sizeof(T) == 4);

// A register of a chip: its number, and in the type what it holds and which byte comes first.
template <register_value T, std::endian Order = std::endian::big>
struct register_of {
  std::uint8_t number;
};

// The bytes from register `first` on, as many as `out` holds: the number is written, and after
// a repeated START the bytes are read. The chip counts on by itself; its data sheet says how
// far.
template <i2c_endpoint Chip>
[[nodiscard]] result<void> read_registers(Chip& chip, std::uint8_t first,
                                          std::span<std::uint8_t> out) noexcept {
  return chip.write_read(bytes(first), out);
}

// What `from` holds.
template <i2c_endpoint Chip, register_value T, std::endian Order>
[[nodiscard]] result<T> read_register(Chip& chip, register_of<T, Order> from) noexcept {
  std::array<std::uint8_t, sizeof(T)> in;
  if (const auto done = chip.write_read(bytes(from.number), in); !done)
    return std::unexpected(done.error());
  const T value = std::bit_cast<T>(in);
  return Order == std::endian::native ? value : std::byteswap(value);
}

// The number and `value` in one transaction. After an error the chip may hold the old value,
// the new one or, where a register has several bytes, a mix: its data sheet says which.
template <i2c_endpoint Chip, register_value T, std::endian Order>
[[nodiscard]] result<void> write_register(Chip& chip, register_of<T, Order> to,
                                          std::type_identity_t<T> value) noexcept {
  const auto part =
      std::bit_cast<std::array<std::uint8_t, sizeof(T)>>(Order == std::endian::native //
                                                             ? value
                                                             : std::byteswap(value));
  std::array<std::uint8_t, 1 + sizeof(T)> out;
  out[0] = to.number;
  for (std::size_t i = 0; i < sizeof(T); ++i)
    out[1 + i] = part[i];
  return chip.write(out);
}

// `head`, and then `body`, as one write: an address in front of the data that goes there. Both
// are copied onto the stack, into Head + Most bytes. `out_of_range` for a body of more than
// Most bytes: nothing is sent. Most is the chip's page, or whatever else it takes at once.
template <std::size_t Most, i2c_endpoint Chip, std::size_t Head>
[[nodiscard]] result<void> write(Chip& chip, const std::array<std::uint8_t, Head>& head,
                                 std::span<const std::uint8_t> body) noexcept {
  if (body.size() > Most)
    return std::unexpected(device_error::out_of_range);
  std::array<std::uint8_t, Head + Most> all;
  __builtin_memcpy(all.data(), head.data(), Head);
  if (!body.empty()) // its data may be null
    __builtin_memcpy(all.data() + Head, body.data(), body.size());
  return chip.write(std::span<const std::uint8_t>(all.data(), Head + body.size()));
}

// Whether a chip answers at `address`: nothing, or why not. `nak_address` means that nobody is
// there, or that the chip is busy; with any other error the bus did not work, and the question
// is open. It reads one byte, since not every controller can send an address alone, and a chip
// may count that byte as taken (from a queue, say).
template <i2c_controller Bus>
[[nodiscard]] result<void> probe(Bus& bus, std::uint8_t address) noexcept {
  std::array<std::uint8_t, 1> byte{};
  return bus.write_read(address, {}, byte);
}

namespace detail {
// `span` in whole microseconds, rounded up and at most what a delay takes. Inline always: with
// a constant it is a constant, and a 32-bit core does no 64-bit division.
[[gnu::always_inline]] constexpr std::uint32_t microseconds_of(time::duration span) noexcept {
  if (span.ns <= 0)
    return 0;
  const std::int64_t us = (span.ns - 1) / 1000 + 1;
  return us > UINT32_MAX ? UINT32_MAX : static_cast<std::uint32_t>(us);
}
} // namespace detail

// wait_until() for a driver whose limits are microseconds that it reckons at run time.
template <delay Delay, class Ask>
[[nodiscard]] result<void> wait_until_us(Delay& delay, std::uint32_t limit_us,
                                         std::uint32_t every_us,
                                         Ask ask) noexcept(noexcept(ask())) {
  if (every_us == 0)
    every_us = 1;
  for (std::uint32_t left = limit_us;;) {
    const result<bool> yes = ask();
    if (!yes)
      return std::unexpected(yes.error());
    if (*yes)
      return {};
    if (left == 0)
      return std::unexpected(device_error::not_ready);
    const std::uint32_t pause = every_us < left ? every_us : left;
    delay.wait_us(pause);
    left -= pause;
  }
}

// Asks at once and then after each pause of `every`, until `ask()` says yes. `ask` returns a
// result<bool>, and an error in it ends the wait. `not_ready` when it still says no after
// `limit`, at which it is asked for the last time.
template <delay Delay, class Ask>
[[nodiscard, gnu::always_inline]] inline result<void>
wait_until(Delay& delay, time::duration limit, time::duration every,
           Ask ask) noexcept(noexcept(ask())) {
  return wait_until_us(delay, detail::microseconds_of(limit), detail::microseconds_of(every), ask);
}

namespace detail {
template <delay Delay, class Transaction>
result<void> when_ready_us(Delay& delay, std::uint32_t limit_us,
                           Transaction transaction) noexcept(noexcept(transaction())) {
  for (std::uint32_t left = limit_us;;) {
    const result<void> done = transaction();
    if (done || done.error() != device_error::nak_address || left == 0)
      return done;
    const std::uint32_t pause = left < 1000 ? left : 1000;
    delay.wait_us(pause);
    left -= pause;
  }
}
} // namespace detail

// `transaction()`, and again after each millisecond for as long as the chip refuses its
// address: how a memory says that it is still storing what it got before. It returns a
// result<void>. Every other error is returned at once, a refused byte too: the chip had taken
// something by then.
//
// For one write or one read a refused address means that the chip took nothing. In a
// write_read the chip may refuse its address the second time, before the read, and the error
// is the same: what was written is then written again. The number of a register or a place in
// a memory may be. **A command that starts or counts something may not:** write it once, and
// wait with a when_ready around the read alone.
//
// **A chip that is not there refuses its address as well.** So `nak_address` comes back only
// after `limit`, in which the chip did not answer once: nobody is there, or it needs longer
// than its data sheet says.
template <delay Delay, class Transaction>
[[nodiscard, gnu::always_inline]] inline result<void>
when_ready(Delay& delay, time::duration limit,
           Transaction transaction) noexcept(noexcept(transaction())) {
  return detail::when_ready_us(delay, detail::microseconds_of(limit), transaction);
}

} // namespace vtr::serial_bus
