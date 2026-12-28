// An SPI bus of a Pico 2, for a program's tasks: `spi<18, 19, 16, 17>`, SCK, MOSI, MISO and a chip
// select (decision 0276).
//
//   static pico::computer computer(pico::spi<18, 19, 16, 17>);
//   auto [bus] = computer.start();
//   auto flash = bus.chip(17, 10'000'000);
//   const auto id = co_await vtr::spi::command<3>(flash, 0x9f);
//
// SCK goes to the chip's SCK, SCL or CLK, MOSI to its MOSI, SDI, DI or DIN, MISO to its MISO, SDO,
// DO or DOUT. The board's drawing calls them SPI SCK, TX and RX. Each has its GPIOs: SCK 2, 6, 10,
// 14, 18, 22 or 26, MOSI the one after it, MISO the one two before it. All three belong to one of
// the chip's two SPI blocks, GPIO 0 to 7 and 16 to 23 to one, the others to the other, and the
// compiler refuses what does not fit. A program has one bus on each block at the most.
//
// A chip select is any GPIO, one for each chip on the bus: `spi<18, 19, 16, 17, 20>`. It is high,
// so that the chip is not asked, whenever nobody decides (rest.hpp). **Before the start-up runs it
// is low**: a pad has its pull-down on after a reset (the RP2350's data sheet, Table 885). Then
// every chip on the bus is selected, and hears no clock. For a chip that must not be, a resistor
// of 10 kOhm from its select to 3.3 V is stronger, and many boards have one.
//
// A chip that starts slowly and then bears more gets its new clock with
// `flash.rate(20'000'000)`.
//
// A display that only listens needs no MISO, a sensor that only tells no MOSI: `no_pin` in its
// place. What is read without a MISO is zeros.
//
// **Each transaction holds the core until it is done**, and nothing else of the program runs
// meanwhile: 32 us for four bytes at 1 MHz.
//
// SPI has no answer that says that a chip is there: `spi::silent` tells whether the bytes look
// like those of none. MISO is pulled up, so that they are ones then.
//
// **Not for an SD card.** While the program reads, MOSI sends zeros, and a card wants ones; a
// transaction has 64 bytes, and a card's block 512; and a card wants 74 clocks before it is
// selected for the first time, which this bus cannot give.
#pragma once

#include <cstdint>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/pico2/basic_computer.hpp>
#include <vtr/pico2/parts.hpp>
#include <vtr/pico2/pins.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/rp2350.hpp>
#include <vtr/rp2350/spi.hpp>
#include <vtr/spi/chip.hpp>
#include <vtr/spi/immediate.hpp>
#include <vtr/spi/spi.hpp>

namespace vtr::pico2 {

// In the place of a MOSI or a MISO that is not wired.
inline constexpr unsigned no_pin = ~0u;

namespace detail {
// The SPI block of a pin (datasheet table 4).
constexpr unsigned spi_block_of(unsigned pin) noexcept { return pin / 8 % 2; }
template <unsigned Pin>
consteval std::uint64_t spi_pin_bit() {
  if constexpr (Pin == no_pin)
    return 0;
  else
    return pin_bit<Pin>();
}
// Not constexpr, so that the compiler refuses a constant that calls it, and names it.
inline void this_pin_is_no_chip_select_of_the_list() noexcept {}
} // namespace detail

// The type of `spi<18, 19, 16, 17>`.
template <unsigned Sck, unsigned Mosi, unsigned Miso, unsigned... Selects>
struct spi_t : wiring {
  static_assert(Sck % 4 == 2, "SCK is on GPIO 2, 6, 10, 14, 18, 22 or 26, the first of the list");
  static_assert(Mosi == no_pin || Mosi % 4 == 3,
                "MOSI is on GPIO 3, 7, 11, 15, 19, 23 or 27, the second of the list");
  static_assert(Miso == no_pin || Miso % 4 == 0,
                "MISO is on GPIO 0, 4, 8, 12, 16, 20, 24 or 28, the third of the list");
  static_assert((Mosi == no_pin || detail::spi_block_of(Mosi) == detail::spi_block_of(Sck)) &&
                    (Miso == no_pin || detail::spi_block_of(Miso) == detail::spi_block_of(Sck)),
                "SCK, MOSI and MISO belong to the chip's two SPI blocks: take MOSI one after SCK, "
                "MISO two before it");
  static_assert(Mosi != no_pin || Miso != no_pin, "an SPI bus has a MOSI, a MISO or both");
  static_assert(sizeof...(Selects) != 0,
                "an SPI bus has a chip select for each chip, after SCK, MOSI and MISO");
  static_assert(detail::apart(pin_bit<Sck>(), detail::spi_pin_bit<Mosi>(),
                              detail::spi_pin_bit<Miso>(), pin_bit<Selects>()...),
                "a pin is twice in one SPI bus");
  static constexpr bool second = detail::spi_block_of(Sck) == 1; // SPI1
  static constexpr rp2350::block_reset block =
      second ? rp2350::block_reset::spi1 : rp2350::block_reset::spi0;
  static constexpr std::uint32_t drives =
                                     (0u | ... | static_cast<std::uint32_t>(pin_bit<Selects>())),
                                 rests_high = drives;
  static constexpr std::uint64_t pins =
      pin_bit<Sck>() | detail::spi_pin_bit<Mosi>() | detail::spi_pin_bit<Miso>() | drives;
  static constexpr std::uint32_t blocks = rp2350::reset_bit(block);
  // The slowest clock. The chip could run at 2,307 Hz, where a byte takes almost as long as the
  // driver waits for one.
  static constexpr std::uint32_t least_hz = 10'000;

  // What start() gives for it.
  template <class Chip>
  class part {
    using registers = typename Chip::registers;
    using lines = rp2350::gpio_chip_selects<registers, sizeof...(Selects)>;
    using driver = rp2350::spi_master<registers, lines>;

  public:
    using controller_type = vtr::spi::immediate<driver>;

    // The GPIO of a chip select, which the compiler looks up in the list.
    class select {
    public:
      consteval select(unsigned pin) noexcept : number_(0) {
        for (const unsigned one : {Selects...}) {
          if (one == pin)
            return;
          ++number_;
        }
        detail::this_pin_is_no_chip_select_of_the_list();
      }
      // Its number for the bus: 0 for the first of the list.
      [[nodiscard]] constexpr std::uint32_t number() const noexcept { return number_; }

    private:
      std::uint32_t number_;
    };

    // What chip() gives: an spi::chip whose clock can change.
    class wired_chip : public vtr::spi::attached_chip<typename controller_type::device_type,
                                                      vtr::paged_buffer_pool<>> {
      using attached =
          vtr::spi::attached_chip<typename controller_type::device_type, vtr::paged_buffer_pool<>>;

    public:
      explicit wired_chip(attached&& from) noexcept : attached(std::move(from)) {}
      // From the next call on the chip bears `max_hz`, as chip() has it: a rate below 10,000 Hz
      // panics. So does a chip that was moved from.
      void rate(std::uint32_t max_hz) noexcept {
        check_rate(max_hz);
        if (!this->device().rate(max_hz))
          vtr::panic("pico2: a rate for an SPI chip that was moved from");
      }
    };

    explicit part(const Chip& chip) noexcept
        : gpio_(detail::gpio_of(chip)),
          driver_(chip.at(second ? rp2350::base::spi1 : rp2350::base::spi0),
                  chip.at(rp2350::base::resets), block, lines(gpio_, {std::uint8_t{Selects}...}),
                  processor_hz),
          bus_(driver_) {}
    part(const part&) = delete;
    part& operator=(const part&) = delete;

    // The chip whose select is wired to that GPIO, a constant of the list. It is an spi::chip for
    // vtr/spi/chip.hpp's calls and for the drivers that are written with them. Nothing is sent
    // yet. One transaction carries 64 bytes at the most, the command among them. The part
    // outlives it.
    //
    // `max_hz` is the fastest clock that the chip bears, from its data sheet. The bus runs at the
    // next rate below it. The fastest is 75 MHz, half of the processor's clock; the RP2350's data
    // sheet says so (12.3.4.4: a prescaler of 2), and in the same place calls 70.5 Mb/s the most.
    // Loose wires want less, some 1,000,000. The mode is in the data sheet too: most chips take
    // mode 0.
    //
    // Panics for a chip select whose chip still exists (`rate()` changes the clock of that one),
    // and for a rate below 10,000 Hz.
    [[nodiscard]] wired_chip chip(select on, std::uint32_t max_hz,
                                  vtr::spi::mode mode = vtr::spi::mode::mode0) noexcept {
      check_rate(max_hz);
      auto attached = vtr::spi::chip_at(
          bus_, buffers_, {.chip_select = on.number(), .mode = mode, .max_hz = max_hz});
      if (!attached)
        vtr::panic("pico2: two chips at one SPI chip select (rate() changes the clock of the one "
                   "that is there)");
      return wired_chip(*std::move(attached));
    }
    // The bus itself, an spi::controller, for spi::chip_at with larger buffers of your own. Its
    // chip selects are numbered as the list has them, from 0.
    [[nodiscard]] controller_type& controller() noexcept { return bus_; }

    // For the computer only (parts.hpp).
    static void first() noexcept {}
    void start(auto&) noexcept {
      (void)driver_.open(); // false only during a DMA exchange, which this part has none of
      rp2350::pad_config out;
      out.pull_mode = rp2350::pull::none;
      out.input = false;
      (void)gpio_.configure(Sck, rp2350::function::spi, out);
      if constexpr (Mosi != no_pin)
        (void)gpio_.configure(Mosi, rp2350::function::spi, out);
      if constexpr (Miso != no_pin) {
        rp2350::pad_config in;
        in.pull_mode = rp2350::pull::up;
        in.output = false;
        (void)gpio_.configure(Miso, rp2350::function::spi, in);
      }
    }
    bool poll() noexcept { return bus_.poll(); }
    static void stop() noexcept {}

  private:
    static void check_rate(std::uint32_t max_hz) noexcept {
      if (max_hz < least_hz)
        vtr::panic("pico2: the clock of an SPI chip is given in Hz, and is 10000 at the least");
    }
    rp2350::gpio<registers> gpio_;
    driver driver_;
    vtr::paged_buffer_pool<> buffers_{64}; // before the bus
    controller_type bus_;
  };
};
template <unsigned Sck, unsigned Mosi, unsigned Miso, unsigned... Selects>
inline constexpr spi_t<Sck, Mosi, Miso, Selects...> spi{};

} // namespace vtr::pico2
