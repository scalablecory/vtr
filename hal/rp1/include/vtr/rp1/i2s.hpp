// RP1's I²S blocks (RP1 Peripherals 3.7: three DW_apb_i2s 1.11a instances, I2S0 to I2S2) as
// decision 0088's i2s::controller: designware::i2s_controller (vtr/designware/i2s.hpp, which
// holds the stream, the FIFOs, the bounds and the gaps) on a claimed block of the endpoint
// layer (rp1.hpp), its bit clock clk_i2s (peripheral::clock_hz()).
//
// What it gives:
//   i2s_block<W, Clock, Depth>  the controller on one claimed block: start(), open(),
//                               poll() (an io::event_source), next_due(), route()
//   i2s_pin_function(pin, n)    Table 4's cell carrying I2Sn's signals on a bank 0 pin
//
// The instances: I2S0 is the clock producer (a master build: the controller role), I2S1
// and I2S2 clock consumers (slave builds: the target role); 3.7 says so, and start() reads
// which from COMP_PARAM_1 (unverified on RP1, the designware README's "To verify on
// hardware"). The role a port opens must match.
//
// The clock: DW_apb_i2s divides nothing, so in the controller role the bit clock is
// clk_i2s itself and the frame rate clk_i2s / (2 x slot bits). clk_i2s has no documented
// default (blocks.hpp's table holds 0): until the composition programs it (clocks.hpp) and
// says so with chip::set_clock_hz(clock_id::i2s, hz), start() and open() refuse
// (unsupported). Each reads the rate again, so a later set_clock_hz takes effect at the next
// open().
//
// Interrupts: the block's one source is a level source. route() points it at a platform
// line; poll(), run when the line is raised (or at next_due() without route), steps the
// controller and then acknowledges the source, so a block still interrupting sends a new
// MSI. With designware::i2s_config::interrupts off, poll() must run at next_due().
//
// The pins: the composition selects the function (gpio_bank::select with i2s_pin_function)
// and the pads. I2S0 (a2) and I2S1 (a4) share GPIO 18 to 27: 18 SCLK, 19 WS, 20 SDI0, 21
// SDO0, 22 SDI1, 23 SDO1, 24 SDI2, 25 SDO2, 26 SDI3, 27 SDO3, so only one of them reaches
// bank 0 at a time; I2S2 has no pins there. The driver uses data line 0 (SDI0, SDO0).
//
// Context: one core, as gpio.hpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vtr/designware/i2s.hpp>
#include <vtr/rp1/gpio.hpp>
#include <vtr/rp1/rp1.hpp>

namespace vtr::rp1 {

// Whether `id` is one of the I²S blocks (3.7: I2S0 to I2S2).
[[nodiscard]] constexpr bool is_i2s(block_id id) noexcept {
  return id >= block_id::i2s0 && id <= block_id::i2s2;
}

// The function of bank 0 pin `pin` that carries I2S `instance`'s signal there (Table 4:
// GPIO 18 to 27, a2 for I2S0 and a4 for I2S1); nothing for another pin or I2S2.
[[nodiscard]] constexpr std::optional<gpio_function> i2s_pin_function(std::uint32_t pin,
                                                                      unsigned instance) noexcept {
  if (pin < 18 || pin > 27 || instance > 1)
    return std::nullopt;
  return instance == 0 ? gpio_function::a2 : gpio_function::a4;
}

// One I²S block (see the header comment). Neither copied nor moved: its port points at it.
// It keeps the block claimed; the chip and `clock` must outlive it.
template <window W, time::clock Clock, std::size_t Depth = 8>
class i2s_block {
public:
  using controller_type = designware::i2s_controller<W, Clock, Depth>;
  using port_type = typename controller_type::port;

  // `config`'s clock_hz is replaced by clk_i2s at start() and open().
  i2s_block(peripheral<W>&& block, Clock& clock, const designware::i2s_config& config) noexcept
      : p_(std::move(block)), c_(p_.registers(), clock, config) {}
  i2s_block(const i2s_block&) = delete;
  i2s_block& operator=(const i2s_block&) = delete;

  // invalid_argument for a block that is not I²S; unsupported while clk_i2s is unknown;
  // then the controller's start (designware::i2s_controller::start). A clock that became
  // unknown touches nothing: an open port goes on, and open() is refused until it is known.
  [[nodiscard]] i2s::result<void> start() noexcept {
    if (!is_i2s(p_.id()))
      return std::unexpected(i2s::error::invalid_argument);
    if (auto r = take_clock(); !r)
      return r;
    return c_.start();
  }
  // unsupported while clk_i2s is unknown; then the controller's open.
  [[nodiscard]] i2s::result<port_type> open(const i2s::stream_config& cfg) noexcept {
    if (auto r = take_clock(); !r)
      return std::unexpected(r.error());
    return c_.open(cfg);
  }
  // The controller's poll, then the source's acknowledge. True if it completed an operation.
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
  i2s::result<void> take_clock() noexcept {
    const std::uint32_t hz = p_.clock_hz();
    if (hz == 0)
      return std::unexpected(i2s::error::unsupported);
    return c_.set_clock_hz(hz);
  }
  peripheral<W> p_;   // the claim
  controller_type c_; // over p_'s registers
};

} // namespace vtr::rp1
