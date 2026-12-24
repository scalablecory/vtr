// The BCM2835 GPIO block (`brcm,bcm2835-gpio`, 0x7e200000; the BCM2836 and BCM2837 have
// the same one): 54 pins, the no-OS implementation of decision 0088's GPIO concepts.
// Written from the BCM2835 ARM Peripherals manual, chapter 6:
//   GPFSELn  0x00..0x14  function select, 10 pins a word, 3 bits a pin
//   GPSETn   0x1c, 0x20  write 1 to drive a pin high (write-only)
//   GPCLRn   0x28, 0x2c  write 1 to drive a pin low (write-only)
//   GPLEVn   0x34, 0x38  the pins' levels (read-only)
//   GPEDSn   0x40, 0x44  event detect status (write 1 to clear)
//   GPRENn   0x4c, 0x50  synchronous rising-edge detect enable
//   GPFENn   0x58, 0x5c  synchronous falling-edge detect enable
//   GPHENn   0x64, 0x68  high-level detect enable; GPLENn 0x70, 0x74: low-level
//   GPARENn, GPAFENn: asynchronous edge detect (not used)
//   GPPUD    0x94        pull-up/down control; GPPUDCLKn 0x98, 0x9c: its clocks
//
// What it gives:
//   gpio_bank<B, Edges, Levels>
//                        the bank: take_gpio<N>() / take_gpio(n) (claim a pin as it is),
//                        take_output<N>(level) / take_input<N>(pull) and their run-time
//                        forms, select() (pin_mux), configure_pad() (pad_control: the pull
//                        only; drive, slew and hysteresis are per group, in pads<B>),
//                        poll() (an io::event_source delivering edges when Edges)
//   gpio_bank::pin<I>    digital_input and digital_output; edge_input when Edges, and
//                        level_input when Levels. Not a toggle_output: the BCM2835 has no
//                        toggle register (decision 0088)
//   pads<B>              the three pad groups' drive, slew and hysteresis (the PM block's
//                        PADS registers, every write with the PM password)
//
// A static pin's write is one store of a constant mask at a constant offset from the
// block's base (`bcm2835_gpio_asm_check` reads the AArch64 code); a run-time pin computes
// its word and mask. The claims cost one bit store when a pin is taken, nothing on access.
//
// Edges (Edges = true): arm() enables the synchronous edge detectors (GPREN, GPFEN), which
// latch one status bit a pin in GPEDS. The interrupt handler only raises its line (GPU
// interrupts 49 and 50, the tree's <2 17> and <2 18>, level-triggered while a status bit is
// set); poll() reads the status of the armed pins, acknowledges it (write 1 to clear) and
// delivers it to each pin's edge_latch, then the caller rearms the line. The status bit does
// not say which edge came: a pin armed for one kind reports that kind; a pin armed for both
// reports the kind its level shows (rising if it is high now and was low at the last
// delivery, falling the other way) and both when the level is where it was (an even number
// of edges, at least two). Three edges between two polls report as one: the hardware does
// not count (decision 0088's `count` is observations). An edge just after the acknowledge
// sets the status again and is the next poll's: for a pin armed for both, poll reads the level
// before the acknowledge and after it, and if they differ the status says which side of it
// the edge was on. A status bit set on a pin nobody armed (firmware left a detector on, say) is
// counted (stray()), all six of the pin's detectors are turned off and the bit is cleared, in
// that order: a level detector would set it again, and the line would stay raised.
//
// The lines: the BCM2835's device tree in Linux says a pin of word 0 raises GPU interrupts 49
// and 52, one of word 1 raises 50, 51 and 52. Linux's driver takes 49 for pins 0 to 27 and 50
// for 28 to 45 instead. poll() reads both words, so a composition that binds 49 and 50 to it
// is right either way.
//
// Levels (Levels = true, with Edges): a pin is a level_input (gpio/level.hpp). wait_level()
// enables the pin's level detector (GPHEN or GPLEN) while a task waits; the status it sets
// cannot be cleared while the level holds, so poll disables it first. A level and an edge
// share the pin's one status bit, so a pin waits for one or the other: the second is refused
// (unsupported).
#pragma once

#include <array>
#include <cstdint>
#include <type_traits>
#include <utility>
#include <vtr/gpio/edge.hpp>
#include <vtr/gpio/gpio.hpp>
#include <vtr/gpio/level.hpp>
#include <vtr/regs/regs.hpp>

namespace vtr::bcm2835 {

namespace gpio_regs {
inline constexpr std::uint32_t fsel = 0x00, set = 0x1c, clear = 0x28, level = 0x34, event = 0x40,
                               rising = 0x4c, falling = 0x58, high = 0x64, low = 0x70,
                               async_rising = 0x7c, async_falling = 0x88, pud = 0x94, pudclk = 0x98;
// GPPUD values.
inline constexpr std::uint32_t pud_off = 0, pud_down = 1, pud_up = 2;
} // namespace gpio_regs

inline constexpr std::uint32_t gpio_pin_count = 54;
// GPPUD's control signal needs 150 cycles of set-up before its clock is asserted and 150
// of hold after (manual 6.1, GPPUD). The driver waits by reading GPLEV0 this many times
// between the writes: each read is a bus transaction of more than one cycle, so the wait
// is at least that long whatever the core's clock.
inline constexpr unsigned gpio_pud_settle_reads = 150;

// GPFSEL's codes.
enum class gpio_function : std::uint8_t {
  input = 0,
  output = 1,
  alt0 = 4,
  alt1 = 5,
  alt2 = 6,
  alt3 = 7,
  alt4 = 3,
  alt5 = 2,
};

// GPSET, GPCLR and GPLEV as gpio::mmio_pin's layout.
struct gpio_layout {
  static constexpr std::uint32_t level = gpio_regs::level, set = gpio_regs::set,
                                 clear = gpio_regs::clear, stride = 4;
};

template <regs::bus B, bool Edges = false, bool Levels = false>
class gpio_bank {
  static_assert(Edges || !Levels, "level waits are polled with the edges");
  friend class gpio::level_awaiter<gpio_bank>;
  friend class gpio::level_waiters<gpio_bank>;
  struct level_fields {
    gpio::level_waiters<gpio_bank> waits; // the suspended level waits
    std::uint32_t high[2]{}, low[2]{};    // the driver's GPHEN and GPLEN copies
  };
  struct no_levels {};
  struct edge_fields {
    std::array<gpio::edge_latch, gpio_pin_count> latches{};
    std::uint32_t rising[2]{}, falling[2]{}; // the driver's GPREN and GPFEN copies
    // The level each pin armed for both edges had at its last delivery (or when armed).
    std::uint32_t last_level[2]{};
    std::uint64_t stray = 0;
    [[no_unique_address]] std::conditional_t<Levels, level_fields, no_levels> levels{};
  };
  struct no_edges {};
  using edge_state = std::conditional_t<Edges, edge_fields, no_edges>;
  using fsel_bits = gpio::bank_bit<gpio::dynamic_index, 10, 3>;

public:
  using function_type = gpio_function;
  static constexpr std::uint32_t count = gpio_pin_count;
  static constexpr bool edges = Edges, levels = Levels;

  explicit gpio_bank(B bus) noexcept : bus_(bus) {}
  gpio_bank(const gpio_bank&) = delete;
  gpio_bank& operator=(const gpio_bank&) = delete;

  // --- pins -----------------------------------------------------------------------------
  // A claimed pin. Moving it moves the claim; destroying it gives the pin back: its edges
  // are disarmed and, if it is an output, it is made an input (it stops driving). A pin in
  // an alternative function keeps it.
  template <gpio::pin_index I>
  class pin {
    using io_type = gpio::mmio_pin<B, gpio_layout, I>;

  public:
    pin() noexcept = default;
    pin(gpio_bank* b, I i) noexcept : b_(b), io_(b->bus_, i) {}
    pin(pin&& o) noexcept : b_(std::exchange(o.b_, nullptr)), io_(o.io_) {}
    pin& operator=(pin&& o) noexcept {
      if (this != &o) {
        reset();
        b_ = std::exchange(o.b_, nullptr);
        io_ = o.io_;
      }
      return *this;
    }
    pin(const pin&) = delete;
    pin& operator=(const pin&) = delete;
    ~pin() { reset(); }

    // The level at the pin (GPLEV), whatever its function.
    [[nodiscard]] bool read() noexcept { return io_.read(); }
    // Drives the pin (GPSET or GPCLR): the level it outputs while it is an output.
    void write(bool v) noexcept { io_.write(v); }
    [[nodiscard]] constexpr I index() const noexcept { return io_.index(); }
    explicit operator bool() const noexcept { return b_ != nullptr; }

    gpio::result<void> arm(gpio::edge e) noexcept
      requires Edges
    {
      return b_->arm(io_.index().value(), e);
    }
    void disarm() noexcept
      requires Edges
    {
      (void)b_->arm(io_.index().value(), gpio::edge::none);
    }
    gpio::edge_awaiter wait_edge(io::cancel_token t = {}) noexcept
      requires Edges
    {
      return gpio::edge_awaiter(b_->e_.latches[io_.index().value()], t);
    }
    // level_input (gpio/level.hpp), through GPHEN or GPLEN. unsupported while the pin's
    // edges are armed, as arm() is while a task waits here.
    gpio::level_awaiter<gpio_bank> wait_level(bool level, io::cancel_token token = {}) noexcept
      requires Levels
    {
      const std::uint32_t n = io_.index().value(); // NOLINT(value-call)
      return gpio::level_awaiter<gpio_bank>(*b_, n, level, token);
    }

  private:
    void reset() noexcept {
      if (b_ != nullptr)
        b_->give_back(io_.index().value());
      b_ = nullptr;
    }
    gpio_bank* b_ = nullptr;
    io_type io_{B{}, I{}};
  };

  // Claims pin N (checked at compile time) and leaves its function, level and pull as
  // they are; in_use when it is taken.
  template <std::uint32_t N>
  gpio::result<pin<gpio::static_index<N>>> take_gpio() noexcept {
    if (auto r = claims_.template claim_static<N>(); !r)
      return std::unexpected(r.error());
    return pin<gpio::static_index<N>>(this, {});
  }
  // Pin n: invalid_argument past the bank, in_use when it is taken.
  gpio::result<pin<gpio::dynamic_index>> take_gpio(std::uint32_t n) noexcept {
    if (auto r = claims_.claim(n); !r)
      return std::unexpected(r.error());
    return pin<gpio::dynamic_index>(this, {n});
  }
  // An output starting at `level`: the level is written before the function, so the line
  // moves at most once.
  template <std::uint32_t N>
  gpio::result<pin<gpio::static_index<N>>> take_output(bool level) noexcept {
    auto p = take_gpio<N>();
    if (p)
      make_output(*p, level);
    return p;
  }
  gpio::result<pin<gpio::dynamic_index>> take_output(std::uint32_t n, bool level) noexcept {
    auto p = take_gpio(n);
    if (p)
      make_output(*p, level);
    return p;
  }
  // An input with pull `p` (pull::leave keeps the pin's).
  template <std::uint32_t N>
  gpio::result<pin<gpio::static_index<N>>> take_input(gpio::pull p = gpio::pull::leave) noexcept {
    auto r = take_gpio<N>();
    if (r)
      make_input(N, p);
    return r;
  }
  gpio::result<pin<gpio::dynamic_index>> take_input(std::uint32_t n,
                                                    gpio::pull p = gpio::pull::leave) noexcept {
    auto r = take_gpio(n);
    if (r)
      make_input(n, p);
    return r;
  }
  [[nodiscard]] bool taken(std::uint32_t n) const noexcept { return claims_.taken(n); }

  // --- pin_mux --------------------------------------------------------------------------
  // Sets pin i's function (a read-modify-write of its GPFSEL word; the interrupt handler
  // never touches GPFSEL). Pins 48 to 53 carry the SD card on the Pi boards.
  template <gpio::pin_index I>
  gpio::result<void> select(I i, gpio_function f) noexcept {
    const std::uint32_t n = i.value();
    if (n >= count)
      return std::unexpected(gpio::error::invalid_argument);
    const gpio::dynamic_index d{n};
    const std::uint32_t off = gpio_regs::fsel + fsel_bits::word(d) * 4;
    const std::uint32_t v = bus_.template read<std::uint32_t>(off);
    bus_.template write<std::uint32_t>(
        off, (v & ~fsel_bits::mask(d)) | (static_cast<std::uint32_t>(f) << fsel_bits::shift(d)));
    return {};
  }
  // Pin n's function as GPFSEL holds it.
  [[nodiscard]] gpio::result<gpio_function> function(std::uint32_t n) noexcept {
    if (n >= count)
      return std::unexpected(gpio::error::invalid_argument);
    const gpio::dynamic_index d{n};
    const std::uint32_t v =
        bus_.template read<std::uint32_t>(gpio_regs::fsel + fsel_bits::word(d) * 4);
    return static_cast<gpio_function>((v >> fsel_bits::shift(d)) & 7u);
  }

  // --- pad_control ----------------------------------------------------------------------
  // The pull (GPPUD's sequence). Drive strength, slew and hysteresis are set per group of
  // pins (pads<B>), so a request for any of them is unsupported and changes nothing.
  template <gpio::pin_index I>
  gpio::result<void> configure_pad(I i, const gpio::pad_config& c) noexcept {
    const std::uint32_t n = i.value();
    if (n >= count)
      return std::unexpected(gpio::error::invalid_argument);
    if (c.drive_ma != 0 || c.slew != gpio::slew::leave || c.schmitt != gpio::schmitt::leave)
      return std::unexpected(gpio::error::unsupported);
    set_pull(n, c.pull);
    return {};
  }

  // --- io::event_source -----------------------------------------------------------------
  // Reads and acknowledges the armed pins' edge status, delivers it, completes the level
  // waits whose pin is there, and resumes waiters with something to report. True if it
  // resumed one.
  bool poll() noexcept
    requires Edges;
  // Status bits found on pins nobody armed: cleared, and the pins' detectors turned off.
  [[nodiscard]] std::uint64_t stray() const noexcept
    requires Edges
  {
    return e_.stray;
  }

  [[nodiscard]] B bus() const noexcept { return bus_; }

private:
  template <class P>
  void make_output(P& p, bool level) noexcept {
    p.write(level);
    (void)select(p.index(), gpio_function::output);
  }
  void make_input(std::uint32_t n, gpio::pull p) noexcept {
    set_pull(n, p);
    (void)select(gpio::dynamic_index{n}, gpio_function::input);
  }
  void give_back(std::uint32_t n) noexcept {
    if constexpr (Edges)
      (void)arm(n, gpio::edge::none);
    if constexpr (Levels)
      if (auto* w = e_.levels.waits.find(n); w != nullptr) {
        end_level_wait(n);
        w->settle(std::unexpected(gpio::error::disarmed)); // resumed by the next poll
      }
    if (const auto f = function(n); f && *f == gpio_function::output)
      (void)select(gpio::dynamic_index{n}, gpio_function::input);
    claims_.release(n);
  }
  void settle() noexcept {
    for (unsigned k = 0; k < gpio_pud_settle_reads; ++k)
      (void)bus_.template read<std::uint32_t>(gpio_regs::level);
  }
  void set_pull(std::uint32_t n, gpio::pull p) noexcept {
    if (p == gpio::pull::leave)
      return;
    const std::uint32_t code = p == gpio::pull::up     ? gpio_regs::pud_up
                               : p == gpio::pull::down ? gpio_regs::pud_down
                                                       : gpio_regs::pud_off;
    const std::uint32_t clk = gpio_regs::pudclk + (n / 32) * 4;
    bus_.template write<std::uint32_t>(gpio_regs::pud, code);
    settle();
    bus_.template write<std::uint32_t>(clk, 1u << (n % 32));
    settle();
    bus_.template write<std::uint32_t>(gpio_regs::pud, gpio_regs::pud_off);
    bus_.template write<std::uint32_t>(clk, 0);
  }
  // Enables detection of `e` on pin n (after clearing its status) or disables it.
  gpio::result<void> arm(std::uint32_t n, gpio::edge e) noexcept
    requires Edges;
  std::uint32_t clear_status(std::uint32_t off, std::uint32_t status, std::uint32_t both) noexcept
    requires Edges;
  void silence(std::uint32_t w, std::uint32_t bits) noexcept
    requires Edges;
  // What gpio/level.hpp's awaiter calls.
  gpio::level_waiters<gpio_bank>& level_waits() noexcept
    requires Levels
  {
    return e_.levels.waits;
  }
  gpio::result<bool> level_now(std::uint32_t n) noexcept
    requires Levels;
  void begin_level_wait(std::uint32_t n, bool level) noexcept
    requires Levels;
  void end_level_wait(std::uint32_t n) noexcept
    requires Levels
  {
    stop_levels(n / 32, 1u << (n % 32));
  }
  void stop_levels(std::uint32_t w, std::uint32_t bits) noexcept
    requires Levels;
  void settle_levels(std::uint32_t w, std::uint32_t bits) noexcept
    requires Levels;
  // The pins of word w whose level detector is on.
  [[nodiscard]] std::uint32_t watched(std::uint32_t w) const noexcept
    requires Levels
  {
    return e_.levels.high[w] | e_.levels.low[w];
  }
  // GPHEN and GPLEN, as write_enables.
  void write_level_enables(std::uint32_t w) noexcept
    requires Levels
  {
    bus_.template write<std::uint32_t>(gpio_regs::high + w * 4, e_.levels.high[w]);
    bus_.template write<std::uint32_t>(gpio_regs::low + w * 4, e_.levels.low[w]);
  }
  // GPREN and GPFEN are written whole from the driver's copy: the bank's only writer.
  void write_enables(std::uint32_t w) noexcept {
    bus_.template write<std::uint32_t>(gpio_regs::rising + w * 4, e_.rising[w]);
    bus_.template write<std::uint32_t>(gpio_regs::falling + w * 4, e_.falling[w]);
  }
  // The edge kind a status bit stands for (see the top of this file).
  gpio::edge kind(std::uint32_t w, std::uint32_t bit, std::uint32_t level) const noexcept {
    const bool r = (e_.rising[w] & bit) != 0, f = (e_.falling[w] & bit) != 0;
    if (r && !f)
      return gpio::edge::rising;
    if (f && !r)
      return gpio::edge::falling;
    const bool now = (level & bit) != 0, before = (e_.last_level[w] & bit) != 0;
    if (now == before)
      return gpio::edge::both;
    return now ? gpio::edge::rising : gpio::edge::falling;
  }

  B bus_;
  gpio::claims<count> claims_;
  // Without edges none of this exists (pay for use): no latches, no copies of the enables.
  [[no_unique_address]] edge_state e_{};
};

// --- pads ------------------------------------------------------------------------------------
// The pad groups' electrical settings: GPIO 0 to 27, 28 to 45 and 46 to 53, each one word
// in the PM block (0x7e100000 + 0x2c, 0x30, 0x34), from the Raspberry Pi documentation's
// "GPIO pads control": DRIVE bits 2:0 (2 mA + 2 mA a step, 2 to 16 mA), HYST bit 3
// (Schmitt input), SLEW bit 4 (1: slew rate not limited), the password 0x5a in 31:24.
namespace pads_regs {
inline constexpr std::uint32_t group0 = 0x2c; // groups at 0x2c, 0x30, 0x34
inline constexpr std::uint32_t password = 0x5a000000u;
inline constexpr std::uint32_t drive_mask = 7u, hyst = 1u << 3, slew = 1u << 4;
} // namespace pads_regs

inline constexpr std::uint32_t pad_groups = 3;
// The group of pin n (n below gpio_pin_count).
constexpr std::uint32_t pad_group_of(std::uint32_t n) noexcept {
  return n < 28 ? 0 : n < 46 ? 1 : 2;
}

template <regs::bus B>
class pads {
public:
  // `pm`: the power-management block (its reg covers the PADS words).
  explicit pads(B pm) noexcept : bus_(pm) {}

  // Sets the group's drive (2 to 16 mA, even), slew and hysteresis; leave keeps one.
  // pull is per pin (gpio_bank::configure_pad): unsupported here. A request the pads
  // cannot take is refused whole and changes nothing.
  gpio::result<void> configure(std::uint32_t group, const gpio::pad_config& c) noexcept {
    if (group >= pad_groups)
      return std::unexpected(gpio::error::invalid_argument);
    if (c.pull != gpio::pull::leave ||
        (c.drive_ma != 0 && (c.drive_ma < 2 || c.drive_ma > 16 || c.drive_ma % 2 != 0)))
      return std::unexpected(gpio::error::unsupported);
    const std::uint32_t off = pads_regs::group0 + group * 4;
    std::uint32_t v = bus_.template read<std::uint32_t>(off) & 0x00ffffffu;
    if (c.drive_ma != 0)
      v = (v & ~pads_regs::drive_mask) | static_cast<std::uint32_t>(c.drive_ma / 2 - 1);
    if (c.schmitt != gpio::schmitt::leave)
      v = c.schmitt == gpio::schmitt::on ? v | pads_regs::hyst : v & ~pads_regs::hyst;
    if (c.slew != gpio::slew::leave)
      v = c.slew == gpio::slew::fast ? v | pads_regs::slew : v & ~pads_regs::slew;
    bus_.template write<std::uint32_t>(off, pads_regs::password | v);
    return {};
  }
  // The group's settings as its register holds them (pull is leave: not a group setting).
  [[nodiscard]] gpio::result<gpio::pad_config> settings(std::uint32_t group) noexcept {
    if (group >= pad_groups)
      return std::unexpected(gpio::error::invalid_argument);
    const std::uint32_t v = bus_.template read<std::uint32_t>(pads_regs::group0 + group * 4);
    gpio::pad_config c;
    c.drive_ma = static_cast<std::uint8_t>(((v & pads_regs::drive_mask) + 1) * 2);
    c.schmitt = (v & pads_regs::hyst) ? gpio::schmitt::on : gpio::schmitt::off;
    c.slew = (v & pads_regs::slew) ? gpio::slew::fast : gpio::slew::slow;
    return c;
  }

private:
  B bus_;
};

} // namespace vtr::bcm2835

#include <vtr/bcm2835/detail/gpio_impl.hpp> // IWYU pragma: export
