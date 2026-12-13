// UART0 and UART1 (datasheet 12.1): each "based on the Arm Primecell UART (PL011)
// (Revision r1p5)", 32-entry FIFOs, UARTCLK from clk_peri, with the PL011's register
// map at the block's base (12.1.8). The port is hal/arm's vtr::arm::pl011::uart as is;
// this header adds what is the RP2350's or the HAT's: the pins (function 2, 9.4) and the
// receiver's UART switch.
//
// The HAT's two ports (hardware/gpsdo-hat/design/notes_gnss.md, "UART switch"):
//   - UART1 (GPIO 4 TX, 5 RX) is the receiver's. Its RX is the module's TXD; its TX
//     reaches the module's RXD through 1 kohm.
//   - UART0 (GPIO 0 TX, 1 RX) is the Pi's, through the TS5A23157 while UART_SEL (GPIO 2)
//     is low; with UART_SEL high the Pi's UART is connected to the receiver instead.
// The rules (hardware/gpsdo-hat/design/interfaces.md, "Firmware rules"): while +3V3_GNSS
// is off, UART_SEL stays low and MCU_U1_TX is not driven (the LC99T forbids voltage on
// its I/O while unpowered); while the Pi has the receiver, UART1's TX is not driven
// either. uart_switch enforces both.
#pragma once

#include <cstdint>
#include <vtr/arm/pl011.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/gpio.hpp>

namespace vtr::rp2350 {

// The PL011 port on an RP2350 UART block: open(clk_peri_hz, baud) etc. (pl011.hpp).
template <regs::bus B>
using uart = arm::pl011::uart<B>;

namespace uart_regs {
// UARTDMACR (12.1.8, Table 1095, offset 0x048): TXDMAE bit 1, RXDMAE bit 0, DMAONERR bit 2. The
// pl011 driver leaves it at its reset value 0 (no DMA requests).
inline constexpr std::uint32_t dmacr = 0x048;
} // namespace uart_regs

// A UART's TX and RX pins.
struct uart_pins {
  std::uint8_t tx, rx;
};
inline constexpr uart_pins uart0_pins{0, 1}; // the Pi's (through the switch)
inline constexpr uart_pins uart1_pins{4, 5}; // the receiver's

// The pins handed to the UART (function 2): RX with a pull-up (an idle line is high, so
// an unconnected RX reads no start bits), TX driven by the UART.
template <regs::bus GB>
bool connect_uart(gpio<GB>& g, uart_pins p) noexcept {
  pad_config rx;
  rx.pull_mode = pull::up;
  rx.output = false;
  pad_config tx;
  tx.pull_mode = pull::none;
  tx.input = false;
  return g.configure(p.rx, function::uart, rx) && g.configure(p.tx, function::uart, tx);
}

// The receiver's UART switch and UART1's pins, kept to the HAT's rules: TX is driven only
// while the receiver is powered and connected to the RP2350; UART_SEL is high only while
// the receiver is powered and given to the Pi; with the receiver unpowered neither pin
// has a pull-up (both released with pull-downs), so nothing puts a voltage on its I/O.
template <regs::bus GB>
class uart_switch {
public:
  static constexpr std::uint8_t uart_sel = 2;

  uart_switch(gpio<GB>& g, uart_pins receiver = uart1_pins) noexcept : g_(&g), rx_(receiver) {}

  // The reset state: receiver unpowered, switch to the RP2350 (UART_SEL low, as its
  // pull-down holds it), TX released with a pull-down. Call before powering the receiver.
  void open() noexcept {
    powered_ = pi_ = false;
    apply();
  }
  // +3V3_GNSS switched: on connects UART1's TX (unless the Pi has the receiver), off
  // releases it and gives the receiver back to the RP2350 first.
  void set_powered(bool on) noexcept {
    powered_ = on;
    if (!on)
      pi_ = false;
    apply();
  }
  // The receiver to the Pi (true) or back to the RP2350. False, changing nothing, when
  // the receiver is unpowered.
  bool give_to_pi(bool on) noexcept {
    if (on && !powered_)
      return false;
    pi_ = on;
    apply();
    return true;
  }
  [[nodiscard]] bool pi_has_receiver() const noexcept { return pi_; }
  [[nodiscard]] bool powered() const noexcept { return powered_; }

private:
  // TX is released before UART_SEL rises, and UART_SEL falls before TX is driven: the two
  // outputs never meet on GNSS_RXD.
  void apply() noexcept {
    if (powered_ && !pi_) {
      (void)g_->output(uart_sel, false);
      (void)connect_uart(*g_, rx_);
      return;
    }
    (void)g_->release(rx_.tx, pull::down);
    if (powered_) { // the Pi has the receiver; its TXD still reaches UART1's RX
      pad_config rx;
      rx.pull_mode = pull::up;
      rx.output = false;
      (void)g_->configure(rx_.rx, function::uart, rx);
    } else {
      (void)g_->release(rx_.rx, pull::down);
    }
    (void)g_->output(uart_sel, powered_ && pi_);
  }

  gpio<GB>* g_;
  uart_pins rx_;
  bool powered_ = false, pi_ = false;
};

} // namespace vtr::rp2350
