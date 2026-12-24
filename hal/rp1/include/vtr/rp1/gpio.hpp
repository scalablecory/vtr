// RP1's GPIO bank 0 (RP1 Peripherals 3.1, 3.3): the 28 pins of the Pi 5's 40-pin header, the
// no-OS implementation of decision 0088's GPIO concepts over the endpoint layer (rp1.hpp).
// It drives three blocks, claimed together: IO_BANK0 (3.1.4, Tables 6 to 18: each pin's
// STATUS and CTRL, and the PCIe interrupt registers), SYS_RIO0 (3.3: the host's registered
// I/O) and PADS_BANK0 (3.1.4, Tables 19 to 21). All three have 2.4's atomic aliases; the
// driver sets, clears and toggles through them, so a pin access is one posted store.
//
// Sources: the IO_BANK0 and PADS_BANK0 offsets and fields, Table 4's functions, the latched
// edges and unlatched levels (3.1.2) and the need for IACK with level interrupts (3.1.2's
// note) are the datasheet's. SYS_RIO0's offsets and that function a5 (SYS_RIO) hands the
// pin's output and enable to them follow Linux's pinctrl-rp1 behaviour (3.3 names OUT, OE,
// NOSYNC_IN and SYNC_IN without offsets): each such constant says `unverified:`.
//
// What it gives:
//   claim_gpio(chip)      the three blocks, claimed together (none when one is taken)
//   gpio_bank<W, Edges>   take_gpio / take_output / take_input (static and run-time pins);
//                         select() (pin_mux: Table 4's functions per pin, others refused);
//                         configure_pad() (pad_control), set_pad() and pad() (every pad
//                         field, input enable and output disable included); set_overrides();
//                         with Edges, poll() (an io::event_source) and route()
//   gpio_bank::pin<I>     digital_input, digital_output and toggle_output (RIO's XOR alias);
//                         with Edges an edge_input and a level_input (a level interrupt)
//
// A pin changes in an order that moves its line once: an output's level and enable are set
// in RIO, then its pad (input enabled, output allowed), then its function. Banks 1 and 2 are
// "reserved for internal use" (3.1's note) and are not driven.
//
// Interrupts (Edges): a pin interrupts the host through PCIE_INTE and PCIE_INTS (Tables 16
// and 18) and the endpoint's source 0 (IO_BANK0), a level source: route() points it at a
// platform line with IACK_EN. poll(), run when the line is raised or periodically when it is
// not routed, reads PCIE_INTS, then each flagged pin's STATUS; it clears a pin's latched
// edges with IRQRESET, delivers them to its edge_latch, completes a level wait, and last
// acknowledges source 0, so a pin still asserting sends a new MSI. STATUS keeps one bit per
// direction: two rising edges between polls are one observation (decision 0088's count).
// IRQRESET clears both, an edge since the STATUS read included: when STATUS lacked a kind the
// pin is armed for, poll reads it once more and delivers an edge the level shows was cleared.
// An edge and the one back, both between the read and IRQRESET, are not seen. A level wait
// enables its pin's level interrupt only while a task waits, and poll disables it before the
// acknowledge, so a level that stays does not interrupt again.
//
// A dropped link reads all ones. PCIE_INTS (bits 31:28 reserved) or a STATUS with a reserved
// bit set is counted in gone(), delivers nothing, and ends the edge and level waits with
// fault; a pad or CTRL read so is a fault. A lost chip raises no interrupt, so only a poll
// that somebody makes finds it: present() asks at any time.
//
// Context: one core. The platform's interrupt handler only raises its line; every call here
// runs on the core that owns the chip.
#pragma once

#include <array>
#include <cstdint>
#include <type_traits>
#include <utility>
#include <vtr/gpio/edge.hpp>
#include <vtr/gpio/gpio.hpp>
#include <vtr/gpio/level.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/rp1/rp1.hpp>

namespace vtr::rp1 {

namespace gpio_regs {
inline constexpr std::uint32_t pin_count = 28; // bank 0 (3.1)
// 2.4's aliases, from a block's base.
inline constexpr std::uint32_t xor_alias = 0x1000, set_alias = 0x2000, clr_alias = 0x3000;

// IO_BANK0 (Table 6): GPIOn_STATUS at 8n, GPIOn_CTRL at 8n + 4; the interrupt registers.
[[nodiscard]] constexpr std::uint32_t status(std::uint32_t pin) noexcept { return 8 * pin; }
[[nodiscard]] constexpr std::uint32_t ctrl(std::uint32_t pin) noexcept { return 8 * pin + 4; }
inline constexpr std::uint32_t intr = 0x100, pcie_inte = 0x11c, pcie_intf = 0x120,
                               pcie_ints = 0x124;
inline constexpr std::uint32_t ints_reserved = 0xf000'0000u; // 31:28 (Tables 9 to 18)
// STATUS (Table 7).
inline constexpr std::uint32_t st_outfromperi = 1u << 8, st_outtopad = 1u << 9,
                               st_oefromperi = 1u << 12, st_oetopad = 1u << 13,
                               st_infrompad = 1u << 17, st_edge_low = 1u << 20,
                               st_edge_high = 1u << 21, st_level_low = 1u << 22,
                               st_level_high = 1u << 23, st_irqcombined = 1u << 28,
                               st_irqtoproc = 1u << 29;
inline constexpr std::uint32_t st_reserved = 0xc000'0000u | 0xc000u | 0xc00u | 0xffu;
// CTRL (Table 8). The IRQMASK bits sit at the STATUS bits of the events they enable.
inline constexpr std::uint32_t ctrl_funcsel_mask = 0x1f, ctrl_fm_shift = 5,
                               ctrl_fm_mask = 0x7fu << 5, ctrl_fm_reset = 4,
                               ctrl_outover_shift = 12, ctrl_oeover_shift = 14,
                               ctrl_inover_shift = 16, ctrl_overrides_mask = 0x3f000u,
                               ctrl_irq_edge_low = 1u << 20, ctrl_irq_edge_high = 1u << 21,
                               ctrl_irq_level_low = 1u << 22, ctrl_irq_level_high = 1u << 23,
                               ctrl_irqreset = 1u << 28, ctrl_irqover_shift = 30;
inline constexpr std::uint32_t ctrl_reset = ctrl_funcsel_mask | ctrl_fm_reset << ctrl_fm_shift;

// PADS_BANK0 (Tables 19 to 21): VOLTAGE_SELECT at 0, GPIOn at 4 + 4n.
inline constexpr std::uint32_t voltage_select = 0x00;
[[nodiscard]] constexpr std::uint32_t pad(std::uint32_t pin) noexcept { return 4 + 4 * pin; }
inline constexpr std::uint32_t pad_od = 1u << 7, pad_ie = 1u << 6, pad_drive_shift = 4,
                               pad_drive_mask = 3u << 4, pad_pue = 1u << 3, pad_pde = 1u << 2,
                               pad_schmitt = 1u << 1, pad_slewfast = 1u << 0;
inline constexpr std::uint32_t pad_reserved = 0xffff'ff00u;

// SYS_RIO0 (3.3): one bit per pin. unverified: Linux pinctrl-rp1's RP1_RIO_OUT, RP1_RIO_OE
// and RP1_RIO_IN offsets, and that RIO_IN is the synchronised input.
inline constexpr std::uint32_t rio_out = 0x00, rio_oe = 0x04, rio_in = 0x08;
} // namespace gpio_regs

// A pin's function: Table 4's columns a0 to a8, and NULL (no function: the reset value).
enum class gpio_function : std::uint8_t {
  a0 = 0,
  a1 = 1,
  a2 = 2,
  a3 = 3,
  a4 = 4,
  a5 = 5,
  a6 = 6,
  a7 = 7,
  a8 = 8,
  null = 31,
  sys_rio = 5,  // the host's registered I/O (SYS_RIO[n] on every pin); a pin's GPIO mode
  proc_rio = 6, // RP1's own processors' RIO
  pio = 7,
};

namespace detail {
// Table 4: bit k of pin n's entry is set when column ak names a function on pin n.
inline constexpr std::array<std::uint16_t, gpio_regs::pin_count> function_table{
    0x1ef, 0x1ef, 0x1ff, 0x1ff, 0x1ff, 0x1ff, 0x1ff, 0x1ff, 0x1ef, 0x1ef,
    0x1ef, 0x1ef, 0x1ff, 0x1ff, 0x1ff, 0x1ff, 0x0f7, 0x0f7, 0x1ff, 0x0ff,
    0x0ff, 0x0ff, 0x0ff, 0x0ff, 0x1f7, 0x1ff, 0x1ff, 0x1ff};
} // namespace detail

// Whether `fn` is a FUNCSEL value at all (a0 to a8, or NULL).
[[nodiscard]] constexpr bool is_function(gpio_function fn) noexcept {
  return static_cast<unsigned>(fn) <= 8 || fn == gpio_function::null;
}
// Whether pin `pin` of bank 0 has function `fn` (3.1.1: "Function selections without a
// named function in this list are reserved"). NULL is valid everywhere.
[[nodiscard]] constexpr bool has_function(std::uint32_t pin, gpio_function fn) noexcept {
  if (pin >= gpio_regs::pin_count || !is_function(fn))
    return false;
  return fn == gpio_function::null ||
         ((detail::function_table[pin] >> static_cast<unsigned>(fn)) & 1u) != 0;
}

// The pad's pull (PUE and PDE: both is the bus keeper, 3.1.3).
enum class pad_pull : std::uint8_t { none, up, down, keeper };
// The pad's DRIVE field (Table 21).
enum class pad_drive : std::uint8_t { ma2 = 0, ma4 = 1, ma8 = 2, ma12 = 3 };

// Every field of a pin's pad register (Table 21). The defaults are an input with the
// output allowed, which an output needs.
struct pad_settings {
  pad_pull pull = pad_pull::none;
  pad_drive drive = pad_drive::ma4;
  bool slew_fast = false;
  bool schmitt = true;
  bool input_enable = true;    // IE: off, the pin reads 0 and its edges stop
  bool output_disable = false; // OD: on, no function drives the pin
  friend constexpr bool operator==(const pad_settings&, const pad_settings&) = default;
};

// The pad register's value for `settings`, and the settings a value holds.
[[nodiscard]] constexpr std::uint32_t pad_word(const pad_settings& settings) noexcept {
  using namespace gpio_regs;
  const pad_settings& s = settings;
  std::uint32_t w = static_cast<std::uint32_t>(s.drive) << pad_drive_shift;
  w |= s.pull == pad_pull::up || s.pull == pad_pull::keeper ? pad_pue : 0u;
  w |= s.pull == pad_pull::down || s.pull == pad_pull::keeper ? pad_pde : 0u;
  w |= (s.slew_fast ? pad_slewfast : 0u) | (s.schmitt ? pad_schmitt : 0u);
  w |= (s.input_enable ? pad_ie : 0u) | (s.output_disable ? pad_od : 0u);
  return w;
}
[[nodiscard]] constexpr pad_settings decode_pad(std::uint32_t word) noexcept {
  using namespace gpio_regs;
  const std::uint32_t w = word;
  const bool up = (w & pad_pue) != 0, down = (w & pad_pde) != 0;
  return {.pull = up && down ? pad_pull::keeper
                  : up       ? pad_pull::up
                  : down     ? pad_pull::down
                             : pad_pull::none,
          .drive = static_cast<pad_drive>((w & pad_drive_mask) >> pad_drive_shift),
          .slew_fast = (w & pad_slewfast) != 0,
          .schmitt = (w & pad_schmitt) != 0,
          .input_enable = (w & pad_ie) != 0,
          .output_disable = (w & pad_od) != 0};
}

// CTRL's OUTOVER, OEOVER and INOVER (Table 8): from the function, inverted, or forced
// (low/high; for the output enable, low disables and high enables).
enum class override_mode : std::uint8_t { normal = 0, invert = 1, low = 2, high = 3 };
// The three overrides of one pin (set_overrides).
struct pin_overrides {
  override_mode output = override_mode::normal;
  override_mode output_enable = override_mode::normal;
  override_mode input = override_mode::normal;
  friend constexpr bool operator==(const pin_overrides&, const pin_overrides&) = default;
};

// PADS_BANK0's VOLTAGE_SELECT (Table 20): the thresholds for the bank's supply. The
// composition states it; the driver never infers it (1.8 V thresholds on a 3.3 V supply may
// damage the chip, 3.1.3). The Pi 5 supplies 3.3 V.
enum class bank_voltage : std::uint8_t { v3_3 = 0, v1_8 = 1 };

// SYS_RIO0's registers as gpio::mmio_pin's layout: OUT written through 2.4's set, clear and
// XOR aliases; the input read from RIO_IN.
struct rio_layout {
  static constexpr std::uint32_t level = gpio_regs::rio_in,
                                 set = gpio_regs::set_alias + gpio_regs::rio_out,
                                 clear = gpio_regs::clr_alias + gpio_regs::rio_out,
                                 toggle = gpio_regs::xor_alias + gpio_regs::rio_out, stride = 4;
};

template <window W, bool Edges>
class gpio_bank;

// IO_BANK0, SYS_RIO0 and PADS_BANK0, claimed from one chip: what a gpio_bank is built from.
// Move-only; destroying it frees the three blocks.
template <window W>
class gpio_blocks {
public:
  gpio_blocks(gpio_blocks&&) noexcept = default;
  gpio_blocks& operator=(gpio_blocks&&) noexcept = default;

  // Claims the three (rp1::chip::claim's errors); none stays claimed when one fails.
  static result<gpio_blocks> claim(chip<W>& from) noexcept {
    auto io = from.claim(block_id::io_bank0);
    if (!io)
      return std::unexpected(io.error());
    auto rio = from.claim(block_id::sys_rio0);
    if (!rio)
      return std::unexpected(rio.error());
    auto pads = from.claim(block_id::pads_bank0);
    if (!pads)
      return std::unexpected(pads.error());
    return gpio_blocks(std::move(*io), std::move(*rio), std::move(*pads));
  }

private:
  template <window, bool>
  friend class gpio_bank;
  gpio_blocks(peripheral<W>&& io, peripheral<W>&& rio, peripheral<W>&& pads) noexcept
      : io_(std::move(io)), rio_(std::move(rio)), pads_(std::move(pads)) {}
  peripheral<W> io_, rio_, pads_;
};

// gpio_blocks<W>::claim(from), with W deduced.
template <window W>
result<gpio_blocks<W>> claim_gpio(chip<W>& from) noexcept {
  return gpio_blocks<W>::claim(from);
}

// Bank 0 (see the header comment). Neither copied nor moved: its pins point at it. It keeps
// its blocks claimed and its chip, which must outlive it.
template <window W, bool Edges = false>
class gpio_bank {
  friend class gpio::level_awaiter<gpio_bank>;
  friend class gpio::level_waiters<gpio_bank>;
  struct edge_fields;
  struct no_edges {};
  using edge_state = std::conditional_t<Edges, edge_fields, no_edges>;

public:
  using function_type = gpio_function;
  static constexpr std::uint32_t count = gpio_regs::pin_count;
  static constexpr bool edges = Edges;
  using level_awaiter = gpio::level_awaiter<gpio_bank>; // wait_level's (gpio/level.hpp)
  // wait_edge's: gpio/edge.hpp's, whose latch knows a disarm only, with fault for a lost link.
  class edge_awaiter : public gpio::edge_awaiter {
  public:
    edge_awaiter(gpio_bank& bank, std::uint32_t pin, io::cancel_token token) noexcept
      requires Edges
        : gpio::edge_awaiter(bank.e_.latches[pin], token), bank_(&bank) {}
    gpio::result<gpio::edge_event> await_resume() noexcept {
      gpio::result<gpio::edge_event> seen = gpio::edge_awaiter::await_resume();
      if (!seen && seen.error() == gpio::error::disarmed && bank_->e_.lost)
        return std::unexpected(gpio::error::fault);
      return seen;
    }

  private:
    gpio_bank* bank_;
  };

  // Writes VOLTAGE_SELECT for `voltage`; nothing else changes until a pin is taken.
  gpio_bank(gpio_blocks<W>&& blocks, bank_voltage voltage) noexcept;
  gpio_bank(const gpio_bank&) = delete;
  gpio_bank& operator=(const gpio_bank&) = delete;

  // --- pins -----------------------------------------------------------------------------
  // A claimed pin. Moving it moves the claim; destroying it gives the pin back: its
  // interrupts are disarmed (a level wait on it completes with disarmed) and RIO stops
  // driving it. Its function and pad stay.
  template <gpio::pin_index I>
  class pin {
    using io_type = gpio::mmio_pin<W, rio_layout, I>;

  public:
    pin() noexcept = default;
    // For gpio_bank only (take_gpio): `owner` must outlive the pin.
    pin(gpio_bank* owner, I index) noexcept : b_(owner), io_(owner->rio_, index) {}
    pin(pin&& other) noexcept : b_(std::exchange(other.b_, nullptr)), io_(other.io_) {}
    pin& operator=(pin&& other) noexcept {
      if (this != &other) {
        reset();
        b_ = std::exchange(other.b_, nullptr);
        io_ = other.io_;
      }
      return *this;
    }
    pin(const pin&) = delete;
    pin& operator=(const pin&) = delete;
    ~pin() { reset(); }

    // The pin's input (RIO_IN): 0 while its pad's input is disabled.
    // A dropped link reads as true: level() tells the two apart.
    [[nodiscard]] bool read() noexcept { return io_.read(); }
    // read(), or fault when RIO_IN reads all ones (one read too). An output's is the level
    // on its pad.
    [[nodiscard]] gpio::result<bool> level() noexcept {
      return b_->level_now(io_.index().value()); // NOLINT(value-call): a pin_index's
    }
    // RIO_OUT through the set or clear alias: the level the pin drives while RIO owns it.
    void write(bool level) noexcept { io_.write(level); }
    // RIO_OUT through the XOR alias: one store, no read.
    void toggle() noexcept { io_.toggle(); }
    [[nodiscard]] constexpr I index() const noexcept { return io_.index(); }
    explicit operator bool() const noexcept { return b_ != nullptr; }

    // edge_input (gpio/edge.hpp): IRQMASK_EDGE_HIGH/LOW, latched edges cleared first.
    gpio::result<void> arm(gpio::edge kinds) noexcept
      requires Edges
    {
      return b_->arm(io_.index().value(), kinds);
    }
    void disarm() noexcept
      requires Edges
    {
      (void)b_->arm(io_.index().value(), gpio::edge::none);
    }
    // Ends with fault when a poll finds the link down; the pin stays armed.
    edge_awaiter wait_edge(io::cancel_token t = {}) noexcept
      requires Edges
    {
      return edge_awaiter(*b_, io_.index().value(), t);
    }
    // level_input (gpio/level.hpp), through the pin's level interrupt; edges may be armed
    // too. fault when RIO_IN reads all ones, or a poll finds the link down.
    level_awaiter wait_level(bool level, io::cancel_token t = {}) noexcept
      requires Edges
    {
      return level_awaiter(*b_, io_.index().value(), level, t);
    }

  private:
    void reset() noexcept {
      if (b_ != nullptr)
        b_->give_back(io_.index().value());
      b_ = nullptr;
    }
    gpio_bank* b_ = nullptr;
    io_type io_{W{}, I{}};
  };

  // Claims a pin and leaves it as it is; in_use when it is taken, invalid_argument past the
  // bank (a static pin past it does not compile).
  template <std::uint32_t N>
  gpio::result<pin<gpio::static_index<N>>> take_gpio() noexcept {
    if (auto r = claims_.template claim_static<N>(); !r)
      return std::unexpected(r.error());
    return pin<gpio::static_index<N>>(this, {});
  }
  gpio::result<pin<gpio::dynamic_index>> take_gpio(std::uint32_t number) noexcept {
    if (auto r = claims_.claim(number); !r)
      return std::unexpected(r.error());
    return pin<gpio::dynamic_index>(this, {number});
  }
  // A RIO output starting at `level`, its pad's input enabled and output allowed (pull,
  // drive, slew and Schmitt kept). fault when its pad reads all ones (nothing is claimed).
  template <std::uint32_t N>
  gpio::result<pin<gpio::static_index<N>>> take_output(bool level) noexcept {
    return take_as(take_gpio<N>(), true, level, gpio::pull::leave);
  }
  gpio::result<pin<gpio::dynamic_index>> take_output(std::uint32_t number, bool level) noexcept {
    return take_as(take_gpio(number), true, level, gpio::pull::leave);
  }
  // A RIO input with pull `pull` (leave keeps the pad's), its output disabled at the pad.
  template <std::uint32_t N>
  gpio::result<pin<gpio::static_index<N>>>
  take_input(gpio::pull pull = gpio::pull::leave) noexcept {
    return take_as(take_gpio<N>(), false, false, pull);
  }
  gpio::result<pin<gpio::dynamic_index>> take_input(std::uint32_t number,
                                                    gpio::pull pull = gpio::pull::leave) noexcept {
    return take_as(take_gpio(number), false, false, pull);
  }
  [[nodiscard]] bool taken(std::uint32_t number) const noexcept { return claims_.taken(number); }
  // Whether the chip answers now: false when the link is down (one read, of RIO_IN). For a
  // program whose bank has nothing armed, since poll() then reads nothing.
  [[nodiscard]] bool present() noexcept { return level_now(0).has_value(); }

  // --- pin_mux --------------------------------------------------------------------------
  // Sets the pin's FUNCSEL, keeping the rest of CTRL (one read, one write).
  // invalid_argument past the bank or for a value that is no FUNCSEL; unsupported for a
  // column Table 4 leaves empty on that pin; fault when CTRL reads all ones. A refused
  // request writes nothing.
  template <gpio::pin_index I>
  gpio::result<void> select(I index, gpio_function fn) noexcept;
  // The pin's FUNCSEL as CTRL holds it.
  [[nodiscard]] gpio::result<gpio_function> function(std::uint32_t number) noexcept;
  // OUTOVER, OEOVER and INOVER (one read, one write of CTRL). IRQOVER stays 0: the driver
  // owns the interrupt path.
  gpio::result<void> set_overrides(std::uint32_t number, const pin_overrides& modes) noexcept;

  // --- pads -----------------------------------------------------------------------------
  // pad_control: pull (up, down, none), drive (2, 4, 8 or 12 mA), slew and Schmitt; the
  // other fields kept. unsupported for another drive strength; invalid_argument past the
  // bank; fault when the pad reads all ones. A refused request writes nothing.
  template <gpio::pin_index I>
  gpio::result<void> configure_pad(I index, const gpio::pad_config& config) noexcept;
  // The whole pad register (pad_word).
  gpio::result<void> set_pad(std::uint32_t number, const pad_settings& settings) noexcept;
  [[nodiscard]] gpio::result<pad_settings> pad(std::uint32_t number) noexcept;

  // --- interrupts (Edges) ---------------------------------------------------------------
  // Points IO_BANK0's source at platform line `line` (peripheral::route's errors; without
  // it, poll() still finds every event when called).
  template <class Lines>
  result<void> route(const Lines& lines, unsigned line) noexcept
    requires Edges
  {
    return blocks_.io_.route(0, lines, line);
  }
  // PCIE_INTS or STATUS reads that said the link was down.
  [[nodiscard]] std::uint64_t gone() const noexcept
    requires Edges
  {
    return e_.gone;
  }
  // Pins whose PCIE_INTS bit was set with nothing for the driver (no armed edge latched,
  // no level waited for).
  [[nodiscard]] std::uint64_t stray() const noexcept
    requires Edges
  {
    return e_.stray;
  }
  // See the header comment. True if it resumed a waiter.
  bool poll() noexcept
    requires Edges;

private:
  struct edge_fields {
    std::array<gpio::edge_latch, gpio_regs::pin_count> latches{};
    gpio::level_waiters<gpio_bank> levels; // the suspended level waits
    std::uint32_t armed = 0;               // pins with edges armed
    bool ack_owed = false;                 // source 0 may be masked: the next poll acknowledges it
    bool lost = false;                     // the last poll that read the chip found the link down
    std::uint64_t gone = 0, stray = 0;
  };

  template <class R>
  R take_as(R p, bool output, bool level, gpio::pull pull) noexcept;
  void give_back(std::uint32_t n) noexcept;
  // Pin n's level, or fault: pin::level(), and what gpio/level.hpp's awaiter asks first.
  gpio::result<bool> level_now(std::uint32_t n) noexcept;
  gpio::result<void> arm(std::uint32_t n, gpio::edge e) noexcept
    requires Edges;
  void handle_pin(std::uint32_t n) noexcept
    requires Edges;
  // The link is down: every wait without an edge to report ends with fault at the service
  // that follows.
  void end_waits() noexcept
    requires Edges;
  [[nodiscard]] gpio::edge last_before_reset(std::uint32_t n) noexcept
    requires Edges;
  // What gpio/level.hpp's awaiter calls.
  gpio::level_waiters<gpio_bank>& level_waits() noexcept
    requires Edges
  {
    return e_.levels;
  }
  void begin_level_wait(std::uint32_t n, bool level) noexcept
    requires Edges;
  void end_level_wait(std::uint32_t n) noexcept
    requires Edges;
  // PCIE_INTE's bit for pin n follows whether anything waits on it.
  void update_enable(std::uint32_t n) noexcept
    requires Edges;
  [[nodiscard]] std::uint32_t level_bit(bool high) const noexcept {
    return high ? gpio_regs::ctrl_irq_level_high : gpio_regs::ctrl_irq_level_low;
  }

  gpio_blocks<W> blocks_;
  W io_, rio_, pads_; // the three blocks' register windows (2.4's aliases at their offsets)
  gpio::claims<count> claims_;
  // Without edges none of this exists (pay for use): no latches, no waiters, no counters.
  [[no_unique_address]] edge_state e_{};
};

} // namespace vtr::rp1

#include <vtr/rp1/detail/gpio.hpp>
