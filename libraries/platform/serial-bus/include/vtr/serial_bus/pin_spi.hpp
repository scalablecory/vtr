// An SPI controller made of ordinary pins, for a board whose SPI block is taken or has no
// driver:
//
//   sb::pin_spi bus(delay, clock, out, in, select);
//   sb::spi_device flash(bus, {.chip_select = 0, .max_hz = 1'000'000});
//
// `out` goes to the chips and `in` comes from them (MOSI, MISO). Several `select` pins, one
// for each chip, are numbered from 0 in their order. A pin is anything with `write(bool)`, or
// `read()` for `in`, as gpio's are; each is an output or an input already, and all of them and
// `delay` outlive the bus. The constructor drives every select high, so that no chip is meant,
// and the clock low.
//
// All four modes. The clock keeps to the chip's `max_hz` by whole microseconds of `delay`, so
// it is 500 kHz at most, and slower by what the pins and the delay take. **The core does
// nothing else meanwhile**: a byte takes 16 us or more.
//
// `fault`, before a pin moves: a chip select that is not there, or a max_hz of 0, which is the
// default of a spi_config and no speed. Nothing else fails: nobody says no on SPI.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <tuple>
#include <utility>
#include <vtr/serial_bus/serial_bus.hpp>

namespace vtr::serial_bus {

namespace detail {
template <class P>
concept output_pin = requires(P& pin, bool level) {
  { pin.write(level) } noexcept;
};
template <class P>
concept input_pin = requires(P& pin) {
  { pin.read() } noexcept -> std::same_as<bool>;
};
} // namespace detail

// The bus: an spi_controller. See the header comment.
template <delay Delay, detail::output_pin Clock, detail::output_pin Out, detail::input_pin In,
          detail::output_pin... Select>
  requires(sizeof...(Select) > 0)
class pin_spi {
public:
  pin_spi(Delay& delay, Clock& clock, Out& out, In& in, Select&... select) noexcept
      : delay_(&delay), clock_(&clock), out_(&out), in_(&in), select_(&select...) {
    (select.write(true), ...);
    clock.write(false);
  }

  [[nodiscard]] bus_result<void> transfer(const spi_config& chip,
                                          std::span<const std::uint8_t> write,
                                          std::span<std::uint8_t> read) noexcept {
    if (chip.chip_select >= sizeof...(Select) || chip.max_hz == 0)
      return std::unexpected(bus_error::fault);
    const bool rest = (static_cast<unsigned>(chip.mode) & 2u) != 0; // CPOL
    const wire line{rest, (static_cast<unsigned>(chip.mode) & 1u) != 0,
                    (500'000 - 1) / chip.max_hz + 1};
    clock_->write(rest); // while no chip looks
    delay_->wait_us(line.half_us);
    select(chip.chip_select, false);
    delay_->wait_us(line.half_us);
    for (const std::uint8_t byte : write)
      (void)exchange(line, byte);
    for (std::uint8_t& byte : read)
      byte = exchange(line, 0x00);
    delay_->wait_us(line.half_us);
    select(chip.chip_select, true);
    delay_->wait_us(line.half_us);
    return {};
  }

private:
  // How one chip wants its bits.
  struct wire {
    bool rest;             // the clock's level between two bits
    bool late;             // CPHA: read at the second edge of a bit, not at the first
    std::uint32_t half_us; // half a period of the clock, at least 1
  };

  std::uint8_t exchange(wire line, std::uint8_t byte) noexcept {
    unsigned in = 0;
    for (int bit = 7; bit >= 0; --bit) {
      if (line.late)
        clock_->write(!line.rest);
      out_->write((byte >> bit & 1) != 0);
      delay_->wait_us(line.half_us);
      clock_->write(line.late ? line.rest : !line.rest); // each side reads its line now
      in = in << 1 | (in_->read() ? 1u : 0u);
      delay_->wait_us(line.half_us);
      if (!line.late)
        clock_->write(line.rest);
    }
    return static_cast<std::uint8_t>(in);
  }

  void select(unsigned chip, bool level) noexcept {
    [&]<std::size_t... I>(std::index_sequence<I...>) {
      ((I == chip ? std::get<I>(select_)->write(level) : void()), ...);
    }(std::index_sequence_for<Select...>{});
  }

  Delay* delay_;
  Clock* clock_;
  Out* out_;
  In* in_;
  std::tuple<Select*...> select_;
};

} // namespace vtr::serial_bus
