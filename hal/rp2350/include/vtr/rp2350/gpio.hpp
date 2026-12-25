// The RP2350's user GPIOs 0 to 47 (datasheet chapter 9): each pin's function select in
// IO_BANK0 (9.4, 9.11.1), its pad in PADS_BANK0 (9.6, 9.11.3), its level and direction
// through the processor's SIO (3.1.3, 9.8), and its edge and level interrupts to proc 0
// (9.5).
//
// A pad resets isolated (ISO = 1, 9.7) with its input buffer off and its pull-down on
// (Table 885): its output stays latched in the reset state until software clears ISO.
// configure() therefore sets the pad, then the function, then clears ISO, so the pin
// changes once, into its configured state. A SIO output's level is written before its
// output enable, so a pin driven high never shows a low pulse first.
#pragma once

#include <cstdint>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/rp2350.hpp>

namespace vtr::rp2350 {

inline constexpr unsigned gpio_count = 48;

namespace gpio_regs {
// IO_BANK0 (Table 681): GPIOn_STATUS at 8n, GPIOn_CTRL at 8n + 4.
inline constexpr std::uint32_t status(unsigned pin) noexcept { return 8 * pin; }
inline constexpr std::uint32_t ctrl(unsigned pin) noexcept { return 8 * pin + 4; }
inline constexpr std::uint32_t ctrl_funcsel_mask = 0x1f;
inline constexpr std::uint32_t ctrl_outover_shift = 12, ctrl_oeover_shift = 14,
                               ctrl_inover_shift = 16, ctrl_irqover_shift = 28;
inline constexpr std::uint32_t status_infrompad = 1u << 17;
// Raw interrupts INTR0..5 (4 bits a pin: level low, level high, edge low, edge high;
// the edges write-one-to-clear) and proc 0's enables, forces and status (Tables 790 on).
inline constexpr std::uint32_t intr0 = 0x230, proc0_inte0 = 0x248, proc0_intf0 = 0x260,
                               proc0_ints0 = 0x278;
// PADS_BANK0 (Tables 883 to 885): VOLTAGE_SELECT at 0, GPIOn at 4 + 4n.
inline constexpr std::uint32_t voltage_select = 0x000;
inline constexpr std::uint32_t pad(unsigned pin) noexcept { return 4 + 4 * pin; }
inline constexpr std::uint32_t pad_iso = 1u << 8, pad_od = 1u << 7, pad_ie = 1u << 6,
                               pad_drive_shift = 4, pad_pue = 1u << 3, pad_pde = 1u << 2,
                               pad_schmitt = 1u << 1, pad_slewfast = 1u << 0;
// SIO (Table 17): GPIO 0 to 31 in the low registers, 32 to 47 in bits 15:0 of the HI ones.
inline constexpr std::uint32_t sio_in = 0x004, sio_hi_in = 0x008, sio_out = 0x010,
                               sio_hi_out = 0x014, sio_out_set = 0x018, sio_hi_out_set = 0x01c,
                               sio_out_clr = 0x020, sio_hi_out_clr = 0x024, sio_out_xor = 0x028,
                               sio_hi_out_xor = 0x02c, sio_oe = 0x030, sio_hi_oe = 0x034,
                               sio_oe_set = 0x038, sio_hi_oe_set = 0x03c, sio_oe_clr = 0x040,
                               sio_hi_oe_clr = 0x044;
} // namespace gpio_regs

// FUNCSEL values: the column of the function table (9.4, Table 677).
enum class function : std::uint8_t {
  hstx_or_jtag = 0,
  spi = 1,
  uart = 2,
  i2c = 3,
  pwm = 4,
  sio = 5,
  pio0 = 6,
  pio1 = 7,
  pio2 = 8,
  clock = 9, // GPCLK, QSPI chip select 1, CORESIGHT trace
  usb = 10,
  uart_aux = 11,
  null = 31,
};

enum class pull : std::uint8_t { none, up, down, keeper }; // keeper: both (9.6.1)
enum class drive : std::uint8_t { ma2 = 0, ma4 = 1, ma8 = 2, ma12 = 3 };

struct pad_config {
  pull pull_mode = pull::down;
  drive strength = drive::ma4;
  bool input = true;  // IE
  bool output = true; // !OD
  bool schmitt = true;
  bool slew_fast = false;
};

// The pad word for `c` (Table 885), ISO left as `isolated`.
constexpr std::uint32_t pad_word(const pad_config& c, bool isolated) noexcept {
  using namespace gpio_regs;
  std::uint32_t w = static_cast<std::uint32_t>(c.strength) << pad_drive_shift;
  if (isolated)
    w |= pad_iso;
  if (!c.output)
    w |= pad_od;
  if (c.input)
    w |= pad_ie;
  if (c.pull_mode == pull::up || c.pull_mode == pull::keeper)
    w |= pad_pue;
  if (c.pull_mode == pull::down || c.pull_mode == pull::keeper)
    w |= pad_pde;
  if (c.schmitt)
    w |= pad_schmitt;
  if (c.slew_fast)
    w |= pad_slewfast;
  return w;
}

// The GPIO interrupt events of a pin (the four INTR bits, 9.5).
enum gpio_event : std::uint8_t {
  level_low = 1,
  level_high = 2,
  edge_low = 4, // a falling edge, latched until acknowledged
  edge_high = 8,
};

template <regs::bus B>
class gpio {
public:
  struct buses {
    B io, pads, sio;
  };
  explicit gpio(buses b) noexcept : io_(b.io), pads_(b.pads), sio_(b.sio) {}
  // The three blocks' buses, for what this class has no call for.
  [[nodiscard]] buses blocks() noexcept { return {io_.bus(), pads_.bus(), sio_.bus()}; }

  // The pin's pad, then its function, then the isolation latch opened (9.7). False for a
  // pin past 47.
  bool configure(unsigned pin, function f, const pad_config& pad = {}) noexcept {
    if (pin >= gpio_count)
      return false;
    pads_.bus().template write<std::uint32_t>(gpio_regs::pad(pin), pad_word(pad, true));
    io_.bus().template write<std::uint32_t>(gpio_regs::ctrl(pin), static_cast<std::uint32_t>(f));
    pads_.bus().template write<std::uint32_t>(gpio_regs::pad(pin) + alias_clr, gpio_regs::pad_iso);
    return true;
  }

  // A SIO output starting at `level`: the level is set while the pin is still an input,
  // then the output enabled, then the pin handed to SIO. A pin that was driven by
  // another function changes once.
  bool output(unsigned pin, bool level, const pad_config& pad = {}) noexcept {
    if (pin >= gpio_count)
      return false;
    write(pin, level);
    sio_write(pin, gpio_regs::sio_oe_set, gpio_regs::sio_hi_oe_set);
    return configure(pin, function::sio, pad);
  }
  // A SIO input with the pad's pull.
  bool input(unsigned pin, pull p = pull::down) noexcept {
    if (pin >= gpio_count)
      return false;
    sio_write(pin, gpio_regs::sio_oe_clr, gpio_regs::sio_hi_oe_clr);
    pad_config pad;
    pad.pull_mode = p;
    pad.output = false;
    return configure(pin, function::sio, pad);
  }
  // Stops driving the pin: SIO output off, function NULL, output disabled at the pad,
  // the pull as given (a line whose far end loses power, 9.6).
  bool release(unsigned pin, pull p = pull::down) noexcept {
    if (pin >= gpio_count)
      return false;
    sio_write(pin, gpio_regs::sio_oe_clr, gpio_regs::sio_hi_oe_clr);
    pad_config pad;
    pad.pull_mode = p;
    pad.output = false;
    return configure(pin, function::null, pad);
  }

  void write(unsigned pin, bool level) noexcept {
    if (pin >= gpio_count)
      return;
    if (level)
      sio_write(pin, gpio_regs::sio_out_set, gpio_regs::sio_hi_out_set);
    else
      sio_write(pin, gpio_regs::sio_out_clr, gpio_regs::sio_hi_out_clr);
  }
  void toggle(unsigned pin) noexcept {
    if (pin < gpio_count)
      sio_write(pin, gpio_regs::sio_out_xor, gpio_regs::sio_hi_out_xor);
  }
  // The SIO output enable alone: with the level held low, an open-drain line (I2C bus
  // recovery) is pulled low (on) or released (off).
  void output_enable(unsigned pin, bool on) noexcept {
    if (pin >= gpio_count)
      return;
    if (on)
      sio_write(pin, gpio_regs::sio_oe_set, gpio_regs::sio_hi_oe_set);
    else
      sio_write(pin, gpio_regs::sio_oe_clr, gpio_regs::sio_hi_oe_clr);
  }
  // The pin's level as the input buffer sees it (0 for a pad whose input is disabled).
  [[nodiscard]] bool read(unsigned pin) noexcept {
    if (pin >= gpio_count)
      return false;
    const std::uint32_t v = sio_.bus().template read<std::uint32_t>(
        pin < 32 ? gpio_regs::sio_in : gpio_regs::sio_hi_in);
    return (v >> (pin % 32)) & 1u;
  }

  // Proc 0's interrupt on the events in `events` (a mask of gpio_event) for `pin`, and
  // none on its others. Latched edges are cleared first, so an edge from before the
  // enable does not interrupt.
  void enable_interrupt(unsigned pin, std::uint8_t events) noexcept {
    if (pin >= gpio_count)
      return;
    const std::uint32_t reg = 4 * (pin / 8), shift = 4 * (pin % 8);
    io_.bus().template write<std::uint32_t>(gpio_regs::intr0 + reg, 0xcu << shift);
    io_.bus().template write<std::uint32_t>(gpio_regs::proc0_inte0 + reg + alias_clr,
                                            0xfu << shift);
    io_.bus().template write<std::uint32_t>(gpio_regs::proc0_inte0 + reg + alias_set,
                                            std::uint32_t{events & 0xfu} << shift);
  }
  // The pin's events that interrupt proc 0 now (masked status).
  [[nodiscard]] std::uint8_t pending(unsigned pin) noexcept {
    if (pin >= gpio_count)
      return 0;
    const std::uint32_t v =
        io_.bus().template read<std::uint32_t>(gpio_regs::proc0_ints0 + 4 * (pin / 8));
    return static_cast<std::uint8_t>((v >> (4 * (pin % 8))) & 0xfu);
  }
  // Clears the pin's latched edges in `events` (levels are not latched, 9.5).
  void acknowledge(unsigned pin, std::uint8_t events) noexcept {
    if (pin >= gpio_count)
      return;
    io_.bus().template write<std::uint32_t>(gpio_regs::intr0 + 4 * (pin / 8),
                                            std::uint32_t{events & 0xcu} << (4 * (pin % 8)));
  }

private:
  void sio_write(unsigned pin, std::uint32_t lo, std::uint32_t hi) noexcept {
    sio_.bus().template write<std::uint32_t>(pin < 32 ? lo : hi, 1u << (pin % 32));
  }

  regs::block<B> io_, pads_, sio_;
};

} // namespace vtr::rp2350
