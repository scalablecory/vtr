// An I2C bus of a Pico 2, for a program's tasks: `i2c<2, 3>`, SDA and SCL (decision 0276).
//
//   static pico::computer computer(pico::i2c<2, 3>);
//   auto [bus] = computer.start();
//   auto sensor = bus.chip(0x48);
//   const auto bytes = co_await vtr::i2c::read_register<2>(sensor, 0x00);
//
// The bus runs at 400 kHz, or as slowly as its slowest chip asks: `i2c<2, 3, 100'000>`.
//
// SDA is on an even GPIO and SCL on an odd one. The chip has two I2C blocks: GPIO 0 and 1 belong
// to one, 2 and 3 to the other, 4 and 5 to the first again, and so on. Both pins belong to one
// block, and a program has one bus on each block at the most.
//
// **Each transaction holds the core until it is done**, and nothing else of the program runs
// meanwhile: 0.12 ms for a register of two bytes at 400 kHz. A chip that holds the clock low
// holds the core until the driver gives up, after some tens of milliseconds.
//
// The two wires want a resistor of some 2 to 5 kOhm each to 3.3 V. The chip's own pull-ups are
// on, and are too weak for 400 kHz. Many a sensor's small board has the resistors.
#pragma once

#include <cstdint>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/i2c/chip.hpp>
#include <vtr/i2c/i2c.hpp>
#include <vtr/i2c/immediate.hpp>
#include <vtr/pico2/basic_computer.hpp>
#include <vtr/pico2/parts.hpp>
#include <vtr/pico2/pins.hpp>
#include <vtr/pico2/start_error.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/i2c.hpp>
#include <vtr/rp2350/rp2350.hpp>
#include <vtr/rp2350/timer.hpp>

namespace vtr::pico2 {

// What computer::start() throws for an I2C bus (start_error.hpp).
enum class i2c_error : std::uint8_t { silent = 7 };
constexpr auto errors_of(i2c_error) noexcept {
  return vtr::list_errors<i2c_error>("pico2 i2c",
                                     {{i2c_error::silent, "an I2C block does not answer"}});
}

namespace detail {
// A pause that holds the core, on the computer's own timer. For the driver's microseconds alone.
template <class Chip>
struct pause {
  [[no_unique_address]] Chip chip;
  void wait_us(std::uint32_t microseconds) const noexcept {
    // A turn reads the timer three times, which takes more than six of the processor's cycles. So
    // a pause is never too short, and it ends too when the timer stands still.
    constexpr std::uint32_t turns_per_us = processor_hz / 1'000'000 / 6;
    rp2350::timer timer(chip.at(rp2350::base::timer0));
    const std::uint64_t from = timer.count();
    for (std::uint32_t turns = (microseconds + 1) * turns_per_us; turns != 0; --turns)
      if (timer.count() - from > microseconds)
        return;
  }
};
} // namespace detail

// The type of `i2c<2, 3>`.
template <unsigned Sda, unsigned Scl, std::uint32_t Hz>
struct i2c_t : wiring {
  static_assert(Sda % 2 == 0, "SDA is on an even GPIO, SCL on an odd one");
  static_assert(Scl % 2 == 1, "SDA is on an even GPIO, SCL on an odd one");
  static_assert(Sda / 2 % 2 == Scl / 2 % 2,
                "SDA and SCL belong to the chip's two I2C blocks: take the GPIO after SDA");
  static_assert(Hz <= 1'000'000, "the chip's I2C cannot run as fast: the most is 1,000,000");
  static_assert(Hz > 1'000'000 || rp2350::i2c_timing_for(processor_hz, Hz).ok,
                "the chip's I2C cannot run as slowly: the least is 1,374");
  static constexpr bool second = Sda / 2 % 2 == 1; // I2C1
  static constexpr rp2350::block_reset block =
      second ? rp2350::block_reset::i2c1 : rp2350::block_reset::i2c0;
  static constexpr std::uint64_t pins = pin_bit<Sda>() | pin_bit<Scl>();
  static constexpr std::uint32_t blocks = rp2350::reset_bit(block);

  // What start() gives for it.
  template <class Chip>
  class part {
    using registers = typename Chip::registers;
    using lines = rp2350::gpio_i2c_lines<registers>;
    using driver = rp2350::i2c_master<registers, lines, detail::pause<Chip>>;

  public:
    using controller_type = vtr::i2c::immediate<driver>;

    explicit part(const Chip& chip) noexcept
        : gpio_(detail::gpio_of(chip)),
          driver_(chip.at(second ? rp2350::base::i2c1 : rp2350::base::i2c0),
                  chip.at(rp2350::base::resets), block, lines(gpio_, Sda, Scl), {chip},
                  processor_hz, Hz),
          bus_(driver_) {}
    part(const part&) = delete;
    part& operator=(const part&) = delete;

    // The chip at a 7-bit address, an i2c::chip for vtr/i2c/chip.hpp's calls and for the drivers
    // that are written with them. Nothing is sent yet: whether somebody answers shows at the
    // first transaction. One transaction carries 64 bytes at the most, the register's number
    // among them. The part outlives it.
    //
    // Panics for an address outside 0x08 to 0x77, for one that is taken already, and when the
    // chip's I2C block has failed for good.
    [[nodiscard]] vtr::i2c::attached_chip<typename controller_type::device_type,
                                          vtr::paged_buffer_pool<>>
    chip(std::uint8_t address) noexcept {
      auto attached = vtr::i2c::chip_at(bus_, buffers_, address, Hz);
      if (!attached)
        vtr::panic(attached.error() == vtr::i2c::error::in_use
                       ? "pico2: two chips at one I2C address"
                   : attached.error() == vtr::i2c::error::fault
                       ? "pico2: the I2C block failed in an earlier transaction and stays off"
                       : "pico2: an I2C address lies between 0x08 and 0x77");
      return *std::move(attached);
    }
    // The bus itself, an i2c::controller, for i2c::chip_at with larger buffers of your own.
    [[nodiscard]] controller_type& controller() noexcept { return bus_; }

    // For the computer only (parts.hpp).
    static void first() noexcept {}
    void start(auto&) {
      if (!driver_.open())
        detail::refuse(i2c_error::silent);
    }
    bool poll() noexcept { return bus_.poll(); }
    static void stop() noexcept {}

  private:
    rp2350::gpio<registers> gpio_;
    driver driver_;
    vtr::paged_buffer_pool<> buffers_{64}; // before the bus
    controller_type bus_;
  };
};
template <unsigned Sda, unsigned Scl, std::uint32_t Hz = 400'000>
inline constexpr i2c_t<Sda, Scl, Hz> i2c{};

} // namespace vtr::pico2
