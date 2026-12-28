// A pin of a Pico 2 that a program looks at or waits for: `input<4>` (decision 0276).
//
//   static pico::computer computer(pico::input<4>);   // a button between GPIO 4 and ground
//   auto [pin] = computer.start();
//   vtr::gpio::button button(pin, computer.time());
//   co_await button.pressed();
//
// The pin is pulled up unless it says otherwise: `input<4, pico::pull::none>`. A press lets
// current through the button to ground, and the pin reads low.
//
// **A pull-down can stick.** On early chips (RP2350-E9) an input with `pull::down` may stay high
// after what drove it has let go. Turn the button round and pull it up, or put a resistor of
// 8.2 kOhm or less on the wire.
#pragma once

#include <cstdint>
#include <vtr/gpio/edge.hpp>
#include <vtr/gpio/gpio.hpp>
#include <vtr/gpio/level.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pico2/parts.hpp>
#include <vtr/pico2/pins.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/rp2350.hpp>

namespace vtr::pico2 {

using rp2350::pull;

// A gpio::edge_input and gpio::level_input. The chip latches an edge until it is looked at: one
// that comes while the program computes is reported afterwards, and two of a kind are one.
template <unsigned Pin, pull With>
struct input_t : wiring {
  static constexpr std::uint64_t pins = pin_bit<Pin>();
  static constexpr std::uint64_t interrupts = std::uint64_t{1} << 21; // IO_IRQ_BANK0

  // What start() gives for it. Its waits are gpio_bank's for one pin, in
  // `hal/rp2350/include/vtr/rp2350/gpio_bank.hpp`: change both.
  template <class Chip>
  class part {
    friend class vtr::gpio::level_awaiter<part>;
    friend class vtr::gpio::level_waiters<part>;

  public:
    explicit part(const Chip& chip) noexcept : chip_(chip) {}
    part(const part&) = delete;
    part& operator=(const part&) = delete;

    // The level at the pin.
    [[nodiscard]] bool read() noexcept { return detail::gpio_of(chip_).read(Pin); }

    // edge_input (vtr/gpio/edge.hpp).
    vtr::gpio::result<void> arm(vtr::gpio::edge edges) noexcept {
      using vtr::gpio::edge;
      ignore(all_edges);
      io_write(rp2350::gpio_regs::intr0 + bank, all_edges << shift); // one from before
      latch_.arm(edges);
      if (edges != edge::none)
        listen(edges == edge::rising    ? std::uint32_t{rp2350::edge_high}
               : edges == edge::falling ? std::uint32_t{rp2350::edge_low}
                                        : all_edges);
      return {};
    }
    void disarm() noexcept { (void)arm(vtr::gpio::edge::none); }
    vtr::gpio::edge_awaiter wait_edge(io::cancel_token stop = {}) noexcept {
      return vtr::gpio::edge_awaiter(latch_, stop);
    }
    // level_input (vtr/gpio/level.hpp).
    vtr::gpio::level_awaiter<part> wait_level(bool level, io::cancel_token stop = {}) noexcept {
      return vtr::gpio::level_awaiter<part>(*this, Pin, level, stop);
    }

    // For the computer only (parts.hpp).
    void first() noexcept {
      ignore(all_edges | all_levels); // what a program before this one waited for
      (void)detail::gpio_of(chip_).input(Pin, With);
    }
    static void start(auto&) noexcept {}
    bool poll() noexcept {
      using vtr::gpio::edge;
      if (listening_ != 0) {
        const std::uint32_t seen =
            (io().template read<std::uint32_t>(rp2350::gpio_regs::proc0_ints0 + bank) >> shift) &
            listening_;
        if ((seen & all_edges) != 0) {
          // Cleared before it is reported: one that comes after this is the next poll's.
          io_write(rp2350::gpio_regs::intr0 + bank, (seen & all_edges) << shift);
          latch_.deliver(((seen & rp2350::edge_high) != 0 ? edge::rising : edge::none) |
                         ((seen & rp2350::edge_low) != 0 ? edge::falling : edge::none));
        }
        if ((seen & all_levels) != 0) {
          end_level_wait(Pin); // now: the task that is resumed may wait for the other level
          level_waits_.find(Pin)->settle({});
        }
      }
      const bool edge_came = latch_.service();
      return level_waits_.service() || edge_came;
    }
    void stop() noexcept { ignore(all_edges | all_levels); }

  private:
    static constexpr std::uint32_t all_edges = rp2350::edge_low | rp2350::edge_high,
                                   all_levels = rp2350::level_low | rp2350::level_high;
    // Four bits for each pin, eight pins in a register.
    static constexpr std::uint32_t bank = 4 * (Pin / 8), shift = 4 * (Pin % 8);

    auto io() noexcept { return chip_.at(rp2350::base::io_bank0); }
    void io_write(std::uint32_t offset, std::uint32_t value) noexcept {
      io().template write<std::uint32_t>(offset, value);
    }
    // Which of the pin's events raise the interrupt, and so are looked at.
    void listen(std::uint32_t events) noexcept {
      listening_ |= events;
      io_write(rp2350::gpio_regs::proc0_inte0 + bank + rp2350::alias_set, events << shift);
    }
    void ignore(std::uint32_t events) noexcept {
      listening_ &= ~events;
      io_write(rp2350::gpio_regs::proc0_inte0 + bank + rp2350::alias_clr, events << shift);
    }

    // What vtr/gpio/level.hpp's awaiter calls.
    vtr::gpio::level_waiters<part>& level_waits() noexcept { return level_waits_; }
    vtr::gpio::result<bool> level_now(std::uint32_t) noexcept { return read(); }
    void begin_level_wait(std::uint32_t, bool level) noexcept {
      listen(level ? rp2350::level_high : rp2350::level_low);
    }
    void end_level_wait(std::uint32_t) noexcept { ignore(all_levels); }

    [[no_unique_address]] Chip chip_;
    std::uint32_t listening_ = 0; // what INTE holds for this pin
    vtr::gpio::edge_latch latch_;
    vtr::gpio::level_waiters<part> level_waits_;
  };
};
template <unsigned Pin, pull With = pull::up>
inline constexpr input_t<Pin, With> input{};

} // namespace vtr::pico2
