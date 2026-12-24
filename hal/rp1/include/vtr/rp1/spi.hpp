// RP1's SPI masters (RP1 Peripherals 3.6: nine DW_apb_ssi instances) as decision 0088's
// spi::controller: designware::ssi_controller (vtr/designware/ssi.hpp, which holds the
// transfers, the bounds and the chip-select rules) on a claimed block of the endpoint layer
// (rp1.hpp), clocked from clk_sys (peripheral::clock_hz()).
//
// What it gives:
//   spi_block<W, Clock, Cs>      the controller on one claimed block: start(), attach(),
//                                poll() (an io::event_source), next_due(), route()
//   spi_gpio_selects<W, Edges, N> N chip selects on bank 0's RIO outputs
//                                (designware::ssi_chip_selects)
//   native_selects(id)           3.6.1's SS_n count per instance
//
// The instances (3.6.1's table): SPI0 has four chip selects, SPI1 and SPI6 three, SPI2, SPI3, SPI5
// and SPI8 two; SPI4 and SPI7 are slaves only and are refused (unsupported). Native selects 0 to
// n-1 are the SS_n lines the composition wired (ssi_config::native_selects; more than the instance
// has is refused at start): without DMA they carry only a transaction that fits the FIFO, in one
// burst (ssi.hpp, "Chip selects"); a select past them is a GPIO one, which carries any length and
// the device's setup, hold and idle times.
//
// DMA (`Dma`, ssi.hpp's "DMA"): two channels of RP1's DMA controller (dma.hpp) move the
// words between RP1's SRAM and DR, paced by the block's handshakes, and a native select
// then carries any length. The leases must lie in the SRAM.
//
// Interrupts: as i2c.hpp (one level source; poll() steps and then acknowledges). With DMA,
// the DMA block's source wakes poll() too: route it to the same line, and call the DMA
// block's acknowledge() after this poll().
//
// The pins: the composition selects the SPI function on SCLK, MOSI, MISO and each native
// SS_n (gpio_bank::select, Table 4). A GPIO select's pin is taken as a RIO output by
// spi_gpio_selects.
//
// Context: one core, as gpio.hpp.
#pragma once

#include <array>
#include <cstdint>
#include <utility>
#include <vtr/designware/ssi.hpp>
#include <vtr/rp1/gpio.hpp>
#include <vtr/rp1/rp1.hpp>

namespace vtr::rp1 {

// The SS_n lines of SPI instance `id` (3.6.1); 0 for a slave-only instance or a block that
// is not SPI.
[[nodiscard]] constexpr std::uint32_t native_selects(block_id id) noexcept {
  switch (id) {
  case block_id::spi0:
    return 4;
  case block_id::spi1:
  case block_id::spi6:
    return 3;
  case block_id::spi2:
  case block_id::spi3:
  case block_id::spi5:
  case block_id::spi8:
    return 2;
  default:
    return 0; // spi4 and spi7 are slaves; anything else is not SPI
  }
}

// Chip selects on N pins of bank 0, as RIO outputs (gpio_bank::take_output). The bank must
// outlive it. drive(i, level) is one store through RIO's set or clear alias.
template <window W, bool Edges, std::size_t N>
class spi_gpio_selects {
public:
  using bank_type = gpio_bank<W, Edges>;
  using pin_type = typename bank_type::template pin<gpio::dynamic_index>;

  spi_gpio_selects() noexcept = default;
  // Takes each pin as an output at `idle_level` (attach then drives it to the device's
  // idle level). gpio_bank::take_output's errors; on one, none stays taken.
  static gpio::result<spi_gpio_selects>
  take(bank_type& bank, const std::array<std::uint32_t, N>& pins, bool idle_level = true) noexcept {
    spi_gpio_selects s;
    for (std::size_t i = 0; i < N; ++i) {
      auto p = bank.take_output(pins[i], idle_level);
      if (!p)
        return std::unexpected(p.error());
      s.pins_[i] = std::move(*p);
    }
    return s;
  }
  [[nodiscard]] std::uint32_t count() const noexcept { return N; }
  void drive(std::uint32_t select, bool level) noexcept { pins_[select].write(level); }

private:
  std::array<pin_type, N> pins_{};
};

// One SPI block (see the header comment). Neither copied nor moved: its devices point at
// it. It keeps the block claimed; the chip and `clock` (and a DMA path's controller) must
// outlive it.
template <window W, time::clock Clock,
          designware::ssi_chip_selects Cs = designware::no_gpio_selects,
          designware::ssi_dma Dma = designware::no_ssi_dma>
class spi_block {
public:
  using controller_type = designware::ssi_controller<W, Clock, Cs, 8, Dma>;
  using device_type = typename controller_type::device;

  // `config`'s clock_hz is replaced by the block's. Its native_selects says how many of the
  // instance's SS_n lines the composition wired (their pins on the SPI function), at most
  // native_selects(id), which start() checks. Chip selects past them are `Cs`'s.
  // `dma`: the DMA path (dma.hpp's ssi_dma_for and designware::ssi_axi_dma), or none.
  spi_block(peripheral<W>&& block, Clock& clock, const designware::ssi_config& config,
            Cs selects = Cs{}, Dma dma = Dma{}) noexcept
      : p_(std::move(block)),
        c_(p_.registers(), clock, with_block(config, p_.clock_hz(), native_selects(p_.id())),
           std::move(selects), std::move(dma)) {}
  spi_block(const spi_block&) = delete;
  spi_block& operator=(const spi_block&) = delete;

  // unsupported for a slave-only instance (SPI4, SPI7) or a block that is not SPI, and
  // invalid_argument for more native selects than the instance has, both before any access;
  // then the controller's start (designware::ssi_controller::start). A block that did not
  // start refuses every attach (fault).
  [[nodiscard]] spi::result<void> start() noexcept {
    if (native_selects(p_.id()) == 0)
      return std::unexpected(spi::error::unsupported);
    return c_.start();
  }
  spi::result<device_type> attach(const spi::device_config& cfg) noexcept { return c_.attach(cfg); }
  // The controller's poll, then the source's acknowledge. True if it completed a transfer.
  bool poll() noexcept {
    const bool any = c_.poll();
    p_.acknowledge(0);
    return any;
  }
  [[nodiscard]] time::instant next_due() const noexcept { return c_.next_due(); }
  // peripheral::route for the block's source.
  template <class L>
  result<void> route(const L& lines, unsigned line) noexcept {
    return p_.route(0, lines, line);
  }
  [[nodiscard]] controller_type& controller() noexcept { return c_; }
  [[nodiscard]] const peripheral<W>& block() const noexcept { return p_; }

private:
  static designware::ssi_config with_block(designware::ssi_config c, std::uint32_t hz,
                                           std::uint32_t selects) noexcept {
    // Too many selects: a config without a clock is not valid(), so start() refuses it.
    c.clock_hz = c.native_selects > selects ? 0 : hz;
    return c;
  }
  peripheral<W> p_;   // the claim
  controller_type c_; // over p_'s registers
};

} // namespace vtr::rp1
