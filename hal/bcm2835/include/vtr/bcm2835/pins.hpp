// The GPIO pins each bus block of the BCM2835 reaches, and their alternative functions
// (BCM2835 ARM Peripherals manual, 6.2), routed with gpio_bank::select (gpio.hpp). A board
// names the group its header wires (the Pi's 40-pin header: BSC1 on 2 and 3, SPI0 on 7 to
// 11, SPI1 on 16 to 21, PWM on 12 and 13 or 18 and 19, PCM on 18 to 21, GPCLK0 on 4).
#pragma once

#include <cstdint>
#include <span>
#include <vtr/bcm2835/gpio.hpp>
#include <vtr/gpio/gpio.hpp>

namespace vtr::bcm2835 {

struct pin_function {
  std::uint8_t pin;
  gpio_function function;
};

namespace pin_groups {
using f = gpio_function;
inline constexpr pin_function bsc0[] = {{0, f::alt0}, {1, f::alt0}}; // SDA0, SCL0
inline constexpr pin_function bsc1[] = {{2, f::alt0}, {3, f::alt0}}; // SDA1, SCL1
inline constexpr pin_function spi0[] = {
    {7, f::alt0}, {8, f::alt0}, {9, f::alt0}, {10, f::alt0}, {11, f::alt0}}; // CE1, CE0, MISO,
                                                                             // MOSI, SCLK
inline constexpr pin_function spi1[] = {{16, f::alt4}, {17, f::alt4}, {18, f::alt4},
                                        {19, f::alt4}, {20, f::alt4}, {21, f::alt4}};
// CE2, CE1, CE0, MISO, MOSI, SCLK
inline constexpr pin_function spi2[] = {{40, f::alt4}, {41, f::alt4}, {42, f::alt4},
                                        {43, f::alt4}, {44, f::alt4}, {45, f::alt4}};
// MISO, MOSI, SCLK, CE0, CE1, CE2
inline constexpr pin_function pwm_12_13[] = {{12, f::alt0}, {13, f::alt0}}; // PWM0, PWM1
inline constexpr pin_function pwm_18_19[] = {{18, f::alt5}, {19, f::alt5}}; // PWM0, PWM1
inline constexpr pin_function pwm_40_41[] = {{40, f::alt0}, {41, f::alt0}}; // PWM0, PWM1
inline constexpr pin_function pcm[] = {
    {18, f::alt0}, {19, f::alt0}, {20, f::alt0}, {21, f::alt0}}; // CLK, FS, DIN, DOUT
// TXD0, RXD0: the PL011 at a Pi's header. A Pi 3's firmware may have it at the Bluetooth radio, at
// 32 and 33 (alt3 there): those go to inputs first, as the receiver has one pin at a time.
inline constexpr pin_function uart0[] = {{14, f::alt0}, {15, f::alt0}};
inline constexpr pin_function uart0_bluetooth_off[] = {{32, f::input}, {33, f::input}};
inline constexpr pin_function gpclk0[] = {{4, f::alt0}};
inline constexpr pin_function gpclk1[] = {{5, f::alt0}};
inline constexpr pin_function gpclk2[] = {{6, f::alt0}};
// CLK, CMD, DAT0 to DAT3 of a Raspberry Pi's card slot, for the one or the other of its two
// SD controllers. A pin has one function, so the card is never on both: route the group
// before the controller's init(), and leave the other controller alone.
inline constexpr pin_function card_sdhost[] = {{48, f::alt0}, {49, f::alt0}, {50, f::alt0},
                                               {51, f::alt0}, {52, f::alt0}, {53, f::alt0}};
inline constexpr pin_function card_sdhci[] = {{48, f::alt3}, {49, f::alt3}, {50, f::alt3},
                                              {51, f::alt3}, {52, f::alt3}, {53, f::alt3}};
} // namespace pin_groups

// Selects each pin's function; the first refusal stops it (pins before it are routed).
template <class Bank>
gpio::result<void> route(Bank& bank, std::span<const pin_function> pins) noexcept {
  for (const auto& p : pins)
    if (auto r = bank.select(gpio::dynamic_index{p.pin}, p.function); !r)
      return r;
  return {};
}

} // namespace vtr::bcm2835
