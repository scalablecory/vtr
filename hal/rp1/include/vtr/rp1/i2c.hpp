// RP1's I2C controllers (RP1 Peripherals 3.5: seven DW_apb_i2c instances, I2C0 to I2C6) as
// decision 0088's i2c::controller: designware::i2c_controller (vtr/designware/i2c.hpp, which
// holds the protocol, the bounds and the recovery) on a claimed block of the endpoint
// layer (rp1.hpp), clocked from clk_sys (peripheral::clock_hz()).
//
// What it gives:
//   i2c_block<W, Clock, Lines>  the controller on one claimed block: start(), attach(),
//                               poll() (an io::event_source), next_due(), route()
//   i2c_gpio_lines<W, Edges>    the bus-clear lines: SCL and SDA through bank 0's output
//                               overrides (gpio.hpp's set_overrides), read through RIO_IN
//
// Interrupts: the block's one source is a level source. route() points it at a platform
// line; poll(), run when the line is raised (or periodically, without route), steps the
// controller and then acknowledges the source, so a block still interrupting sends a new
// MSI. With designware::i2c_config::interrupts off, poll() must run at next_due().
//
// The pins: the composition selects the I2C function on SCL and SDA (gpio_bank::select,
// Table 4) and their pads (pull-up, Schmitt, slow slew: 3.5's pad note). i2c_gpio_lines
// claims the two pins so nothing else drives them; it does not change their function: it
// overrides the pad's output and output enable, which take the line from the block whatever
// the function (3.1.4, Table 8's OUTOVER and OEOVER).
//
// Context: one core, as gpio.hpp.
#pragma once

#include <cstdint>
#include <utility>
#include <vtr/designware/i2c.hpp>
#include <vtr/rp1/gpio.hpp>
#include <vtr/rp1/rp1.hpp>

namespace vtr::rp1 {

// Whether `id` is one of the I2C blocks (3.5: I2C0 to I2C6).
[[nodiscard]] constexpr bool is_i2c(block_id id) noexcept {
  return id >= block_id::i2c0 && id <= block_id::i2c6;
}

// SCL and SDA of one bus for designware's bus clear (designware::i2c_lines). Takes the two
// pins from `bank` (which must outlive it) and leaves their function as it is. Released:
// OEOVER forces the output off and the pull-up holds the line; pulled: OUTOVER low with
// OEOVER on. to_i2c() gives both back to the block (overrides normal). A set_overrides
// failure (CTRL reading all ones) leaves the line as it was; the reads then say what the
// bus does, which is all the recovery acts on.
template <window W, bool Edges = false>
class i2c_gpio_lines {
public:
  using bank_type = gpio_bank<W, Edges>;
  using pin_type = typename bank_type::template pin<gpio::dynamic_index>;

  i2c_gpio_lines() noexcept = default;
  // in_use when either pin is taken; invalid_argument past the bank or for one pin twice.
  static gpio::result<i2c_gpio_lines> take(bank_type& bank, std::uint32_t scl_pin,
                                           std::uint32_t sda_pin) noexcept {
    if (scl_pin == sda_pin)
      return std::unexpected(gpio::error::invalid_argument);
    auto scl = bank.take_gpio(scl_pin);
    if (!scl)
      return std::unexpected(scl.error());
    auto sda = bank.take_gpio(sda_pin);
    if (!sda)
      return std::unexpected(sda.error());
    return i2c_gpio_lines(bank, std::move(*scl), std::move(*sda), scl_pin, sda_pin);
  }

  void to_gpio() noexcept {
    release(scl_n_);
    release(sda_n_);
  }
  void to_i2c() noexcept {
    (void)bank_->set_overrides(scl_n_, {});
    (void)bank_->set_overrides(sda_n_, {});
  }
  void pull_scl(bool on) noexcept { on ? pull(scl_n_) : release(scl_n_); }
  void pull_sda(bool on) noexcept { on ? pull(sda_n_) : release(sda_n_); }
  [[nodiscard]] bool scl() noexcept { return scl_.read(); }
  [[nodiscard]] bool sda() noexcept { return sda_.read(); }

private:
  i2c_gpio_lines(bank_type& bank, pin_type&& scl, pin_type&& sda, std::uint32_t scl_n,
                 std::uint32_t sda_n) noexcept
      : bank_(&bank), scl_(std::move(scl)), sda_(std::move(sda)), scl_n_(scl_n), sda_n_(sda_n) {}
  void release(std::uint32_t n) noexcept {
    (void)bank_->set_overrides(n, {.output = override_mode::low,
                                   .output_enable = override_mode::low});
  }
  void pull(std::uint32_t n) noexcept {
    (void)bank_->set_overrides(n, {.output = override_mode::low,
                                   .output_enable = override_mode::high});
  }

  bank_type* bank_ = nullptr;
  pin_type scl_, sda_;                   // the claims, and RIO_IN for each line
  std::uint32_t scl_n_ = 0, sda_n_ = 0; // their numbers in bank 0
};

// One I2C block (see the header comment). Neither copied nor moved: its devices point at it.
// It keeps the block claimed; the chip and `clock` must outlive it.
template <window W, time::clock Clock, designware::i2c_lines Lines = designware::no_lines>
class i2c_block {
public:
  using controller_type = designware::i2c_controller<W, Clock, Lines>;
  using device_type = typename controller_type::device;

  // `config`'s clock_hz is replaced by the block's (peripheral::clock_hz()).
  i2c_block(peripheral<W>&& block, Clock& clock, const designware::i2c_config& config,
            Lines lines = Lines{}) noexcept
      : p_(std::move(block)), c_(p_.registers(), clock, with_clock(config, p_.clock_hz()),
                                 std::move(lines)) {}
  i2c_block(const i2c_block&) = delete;
  i2c_block& operator=(const i2c_block&) = delete;

  // invalid_argument for a block that is not I2C, or no known clk_sys; then the
  // controller's start (designware::i2c_controller::start).
  i2c::result<void> start() noexcept {
    if (!is_i2c(p_.id()))
      return std::unexpected(i2c::error::invalid_argument);
    return c_.start();
  }
  i2c::result<device_type> attach(const i2c::device_config& cfg) noexcept {
    return c_.attach(cfg);
  }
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
  static designware::i2c_config with_clock(designware::i2c_config c, std::uint32_t hz) noexcept {
    c.clock_hz = hz;
    return c;
  }
  peripheral<W> p_;   // the claim
  controller_type c_; // over p_'s registers
};

} // namespace vtr::rp1
