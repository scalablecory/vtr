// SPI0 and SPI1, Arm PrimeCell SSP (PL022) blocks (datasheet 12.3), 8-bit Motorola frames.
//
// spi_master: the HAT's SPI1, shared by the TDCs, DACs and the synthesizer, each with its
// own chip select on a SIO GPIO (the SSP's own CSn pulses high between frames when
// SPH = 0, modes 0 and 2, 12.3.4.10 and 12.3.4.12). A transfer selects the device, clocks out the
// write bytes and then zeros while it collects the read bytes, and deselects: the spi_controller
// contract of the HAT's bus interface (serial.hpp). It keeps at most eight frames in flight (the RX
// FIFO's depth), so the receive FIFO cannot overrun however slowly it is read.
//
// spi_slave: SPI0 as the Raspberry Pi's device: bytes the Pi clocks in are read with
// get, bytes for it to clock out are queued with put. SSPCLK (clk_peri) must be at least
// 12 times the Pi's SCK (12.3.4.4): 12.5 MHz at 150 MHz.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/dma.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/rp2350.hpp>
#include <vtr/rp2350/serial.hpp>

namespace vtr::rp2350 {

namespace spi_regs { // Table 1152
inline constexpr std::uint32_t cr0 = 0x000, cr1 = 0x004, dr = 0x008, sr = 0x00c, cpsr = 0x010,
                               imsc = 0x014, ris = 0x018, mis = 0x01c, icr = 0x020, dmacr = 0x024;
// SSPCR0 (Table 1153): SCR 15:8, SPH 7, SPO 6, FRF 5:4 (0: Motorola), DSS 3:0 (7: 8 bits).
inline constexpr std::uint32_t cr0_sph = 1u << 7, cr0_spo = 1u << 6, cr0_dss_8 = 7,
                               cr0_scr_shift = 8;
// SSPCR1 (Table 1154).
inline constexpr std::uint32_t cr1_lbm = 1u << 0, cr1_sse = 1u << 1, cr1_ms = 1u << 2,
                               cr1_sod = 1u << 3;
// SSPSR (Table 1156).
inline constexpr std::uint32_t sr_tfe = 1u << 0, sr_tnf = 1u << 1, sr_rne = 1u << 2,
                               sr_rff = 1u << 3, sr_bsy = 1u << 4;
// SSPRIS / SSPICR (Tables 1159, 1161): receive overrun, receive timeout.
inline constexpr std::uint32_t ris_ror = 1u << 0, ris_rt = 1u << 1;
// SSPDMACR (Table 1162).
inline constexpr std::uint32_t dmacr_rxdmae = 1u << 0, dmacr_txdmae = 1u << 1;
inline constexpr unsigned fifo_depth = 8;
} // namespace spi_regs

// The SSP's bit rate: SSPCLK / (CPSDVSR * (1 + SCR)), CPSDVSR even 2 to 254, SCR 0 to 255.
struct spi_rate {
  std::uint8_t cpsdvsr = 0; // 0: none reaches the request
  std::uint8_t scr = 0;
  std::uint32_t hz = 0;
};
// The fastest rate whose exact value is at or below `max_hz` (the smallest divisor
// CPSDVSR x (1 + SCR); the lowest prescaler among equals). `hz` is the rate rounded down.
constexpr spi_rate spi_rate_for(std::uint32_t clk_hz, std::uint32_t max_hz) noexcept;

constexpr std::uint32_t spi_cr0(spi_mode m, std::uint8_t scr) noexcept;

// Chip selects: `count()` of them, `select(i)` and `deselect(i)`.
template <class C>
concept chip_selects = requires(C& c, unsigned i) {
  { c.count() } noexcept -> std::convertible_to<unsigned>;
  { c.select(i) } noexcept;
  { c.deselect(i) } noexcept;
};

// Active-low chip selects on SIO GPIOs. open() drives each high (deselected) before
// enabling its output, so no device sees a select pulse at start-up.
template <regs::bus GB, std::size_t N>
class gpio_chip_selects {
public:
  gpio_chip_selects(gpio<GB>& g, std::array<std::uint8_t, N> pins) noexcept : g_(&g), pins_(pins) {}
  bool open() noexcept;
  [[nodiscard]] unsigned count() const noexcept { return N; }
  void select(unsigned i) noexcept;
  void deselect(unsigned i) noexcept;

private:
  gpio<GB>* g_;
  std::array<std::uint8_t, N> pins_;
};

template <regs::bus B, chip_selects CS>
class spi_master {
public:
  // `clk_hz` is clk_peri's rate (clocks<B>::peri_hz()); `resets_bus` and `which` (spi0 or
  // spi1) reset the block after a timeout.
  spi_master(B bus, B resets_bus, block_reset which, CS cs, std::uint32_t clk_hz) noexcept
      : r_(bus), resets_(resets_bus), block_(which), cs_(cs), clk_hz_(clk_hz) {}

  // The SSP off as a master, its interrupts and DMA requests off, the selects released. Needs
  // clk_peri and the block out of reset. False, touching nothing, while a DMA exchange runs.
  [[nodiscard]] bool open() noexcept;
  // clk_peri changed (a reference switch): the next transfer reprograms the divider.
  void set_clock(std::uint32_t clk_hz) noexcept;

  // One chip-select assertion: `w` clocked out, what arrives meanwhile dropped, then
  // `r.size()` zeros clocked out and what arrives kept in `r`. fault: a chip select past
  // the last, a rate below the slowest divider, or received data lost; timeout: the
  // shifter made no progress for max_polls status reads.
  [[nodiscard]] bus_result<void> transfer(const spi_config& cfg, std::span<const std::uint8_t> w,
                                          std::span<std::uint8_t> r) noexcept;

  // The rate at which a chip that bears `max_hz` is run: 0 when the clock cannot be so slow.
  [[nodiscard]] std::uint32_t clock_hz(std::uint32_t max_hz) const noexcept;
  [[nodiscard]] unsigned chip_selects() const noexcept { return cs_.count(); }

  // The rate the last transfer ran at.
  [[nodiscard]] std::uint32_t rate_hz() const noexcept { return current_.hz; }

  // --- DMA (12.3.4.13 and 12.6) ----------------------------------------------------------
  // A full-duplex frame moved by two DMA channels while the CPU does other work: `n` bytes
  // from `tx_addr` clocked out, the `n` that arrive meanwhile written to `rx_addr` (bus
  // addresses: the buffers belong to the exchange until it ends). The RX channel is paced
  // by the SSP's RX request, the TX channel by its TX request; as each received byte
  // needs a sent one, round-robin arbitration (12.6) keeps RX level with TX however busy
  // the other channels are, so the RX FIFO cannot overrun.
  // start_exchange selects the device and starts both; poll_exchange reports pending
  // (false) or done (true: the select released), or fault after a DMA bus error or an
  // overrun; abort_exchange (the caller's deadline passed) stops both channels, resets the
  // block so nothing queued goes out later, releases the select and returns timeout.
  // Each ends with the SSP's DMA requests off. fault from start_exchange: a bad request,
  // an exchange already running, or a channel that would not start (nothing selected).
  struct dma_channels {
    unsigned tx, rx;
    std::uint32_t dr; // the SSP's SSPDR bus address (base::spi1 + spi_regs::dr)
  };
  template <regs::bus DB>
  bus_result<void> start_exchange(const spi_config& cfg, dma<DB>& d, dma_channels ch,
                                  std::uint32_t tx_addr, std::uint32_t rx_addr,
                                  std::uint32_t n) noexcept;
  template <regs::bus DB>
  bus_result<bool> poll_exchange(dma<DB>& d) noexcept;
  template <regs::bus DB>
  bus_result<void> abort_exchange(dma<DB>& d) noexcept;
  [[nodiscard]] bool exchanging() const noexcept { return exch_.active; }

private:
  // Both channels aborted, the SSP stopped and reset (its FIFOs emptied), the select
  // released. False if the abort or the reset did not finish.
  template <regs::bus DB>
  bool stop_exchange(dma<DB>& d) noexcept;
  bool reset_block() noexcept;
  // Words a failed transfer left behind, and its overrun flag.
  void drain() noexcept;

  // CR0 and CPSR for the mode and rate, written with the SSP disabled (and idle) only
  // when they change.
  bool program(const spi_config& cfg) noexcept;

  struct programmed {
    std::uint32_t hz = 0, cr0 = 0;
    std::uint8_t cpsdvsr = 0;
  };
  struct exchange {
    bool active = false;
    unsigned cs = 0;
    dma_channels ch{};
  };
  regs::block<B> r_;
  B resets_;
  block_reset block_;
  CS cs_;
  std::uint32_t clk_hz_;
  programmed current_{};
  exchange exch_{};
};

template <regs::bus B>
class spi_slave {
public:
  explicit spi_slave(B bus) noexcept : r_(bus) {}

  // A slave in `mode`, 8-bit frames: the mode bit written while the SSP is disabled
  // (Table 1154), the prescaler at 12.3.4.4's slave value. Received words and queued
  // replies of an earlier session are dropped by the block's reset, not here.
  void open(spi_mode mode) noexcept;
  void close() noexcept { r_.bus().template write<std::uint32_t>(spi_regs::cr1, spi_regs::cr1_ms); }
  // The fastest SCK the Pi may use: SSPCLK / 12.
  [[nodiscard]] static constexpr std::uint32_t max_sck_hz(std::uint32_t clk_hz) noexcept;

  // A byte for the Pi's next frame; false when the TX FIFO is full.
  bool put(std::uint8_t v) noexcept;
  // A byte the Pi sent; false when none waits.
  bool get(std::uint8_t& v) noexcept;
  // Whether the Pi sent a byte into a full RX FIFO (it was lost) since the last call.
  bool take_overrun() noexcept;

private:
  regs::block<B> r_;
};

} // namespace vtr::rp2350

#include <vtr/rp2350/detail/spi_impl.hpp> // IWYU pragma: export
