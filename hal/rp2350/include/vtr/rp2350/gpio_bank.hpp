// The user GPIOs as pins that are taken once and can be waited for (decision 0243, item 14;
// the concepts are decision 0088's, in vtr/gpio/):
//
//   rp2350::gpio_bank pins(gpio);                          // over gpio.hpp's gpio
//   auto button = pins.take_input<4>(vtr::gpio::pull::up); // in_use when it is taken
//   auto lamp = pins.take_output<17>(false);
//   ... co_await button->wait_edge() ...                   // poll() resumes it
//
//   gpio_bank<B>          take_input, take_output, and poll(), an io::event_source
//   gpio_bank<B>::pin<I>  digital_input, toggle_output, edge_input and level_input
//
// `gpio` itself is for a program that waits for nothing: it has the pads, the functions and
// the interrupts, and keeps no account. The two may be used side by side, for other pins. The
// bank knows only of the pins that it gave out.
//
// Edges and levels. The chip latches a pin's rising and its falling edge apart (INTR, 9.5), so
// a report always names its kind. A level has bits of its own, so one pin can be waited for by
// its edges and by its level at once. poll() reads proc 0's masked status (INTS) of the pins
// that are waited for, eight pins in a read, and clears the edges before it reports them: one
// that comes after that is the next poll's.
//
// An interrupt is not needed. A program that sleeps binds IO_IRQ_BANK0 (21): it is raised
// while a pin that is waited for has something to report, and poll() ends that. The handler
// only wakes the loop, which polls and then arms the line again.
//
// **A pull-down can stick.** On early chips (RP2350-E9) an input whose pull-down is on may stay
// high after what drove it has let go. Pull the pin up and let the button connect it to
// ground, or put a resistor of 8.2 kOhm or less on the wire. A pin has its pull-down on after
// a reset, and `pull::leave` keeps it.
#pragma once

#include <array>
#include <cstdint>
#include <utility>
#include <vtr/gpio/edge.hpp>
#include <vtr/gpio/gpio.hpp>
#include <vtr/gpio/level.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/gpio.hpp>

namespace vtr::rp2350 {

// The pins that a program takes, and what waits for them.
template <regs::bus B>
class gpio_bank {
  friend class vtr::gpio::level_awaiter<gpio_bank>;
  friend class vtr::gpio::level_waiters<gpio_bank>;

public:
  static constexpr std::uint32_t count = gpio_count;

  explicit gpio_bank(const gpio<B>& registers) noexcept : gpio_(registers) {}
  gpio_bank(const gpio_bank&) = delete;
  gpio_bank& operator=(const gpio_bank&) = delete;

  // A pin that was taken. The bank outlives it. Moving it moves the claim. Destroyed, it is
  // given back: it drives nothing, keeps its pull, and who waits for it ends `disarmed`.
  template <vtr::gpio::pin_index I>
  class pin {
  public:
    pin() noexcept = default;
    pin(gpio_bank* bank, I index) noexcept : bank_(bank), index_(index) {}
    pin(pin&& other) noexcept : bank_(std::exchange(other.bank_, nullptr)), index_(other.index_) {}
    pin& operator=(pin&& other) noexcept {
      if (this != &other) {
        reset();
        bank_ = std::exchange(other.bank_, nullptr);
        index_ = other.index_;
      }
      return *this;
    }
    pin(const pin&) = delete;
    pin& operator=(const pin&) = delete;
    ~pin() { reset(); }

    // The level at the pin.
    [[nodiscard]] bool read() noexcept { return bank_->gpio_.read(number()); }
    // The level that an output drives.
    void write(bool level) noexcept { bank_->gpio_.write(number(), level); }
    void toggle() noexcept { bank_->gpio_.toggle(number()); }
    [[nodiscard]] constexpr I index() const noexcept { return index_; }
    explicit operator bool() const noexcept { return bank_ != nullptr; }

    // edge_input (vtr/gpio/edge.hpp).
    vtr::gpio::result<void> arm(vtr::gpio::edge edges) noexcept {
      bank_->arm(number(), edges);
      return {};
    }
    void disarm() noexcept { bank_->arm(number(), vtr::gpio::edge::none); }
    vtr::gpio::edge_awaiter wait_edge(io::cancel_token stop = {}) noexcept {
      return vtr::gpio::edge_awaiter(bank_->latches_[number()], stop);
    }
    // level_input (vtr/gpio/level.hpp).
    vtr::gpio::level_awaiter<gpio_bank> wait_level(bool level,
                                                   io::cancel_token stop = {}) noexcept {
      return vtr::gpio::level_awaiter<gpio_bank>(*bank_, number(), level, stop);
    }

  private:
    [[nodiscard]] constexpr std::uint32_t number() const noexcept {
      return index_.value(); // NOLINT(value-call)
    }
    void reset() noexcept {
      if (bank_ != nullptr)
        bank_->give_back(number());
      bank_ = nullptr;
    }
    gpio_bank* bank_ = nullptr;
    [[no_unique_address]] I index_{};
  };

  // An output that starts at `level`: the wire moves once at most. in_use when the pin is
  // taken. A number past the bank does not compile, and is invalid_argument at run time.
  template <std::uint32_t N>
  vtr::gpio::result<pin<vtr::gpio::static_index<N>>> take_output(bool level) noexcept {
    return as_output(take(vtr::gpio::static_index<N>{}), level);
  }
  vtr::gpio::result<pin<vtr::gpio::dynamic_index>> take_output(std::uint32_t number,
                                                               bool level) noexcept {
    return as_output(take(vtr::gpio::dynamic_index{number}), level);
  }
  // An input with a pull; `leave` keeps the pin's own.
  template <std::uint32_t N>
  vtr::gpio::result<pin<vtr::gpio::static_index<N>>>
  take_input(vtr::gpio::pull with = vtr::gpio::pull::leave) noexcept {
    return as_input(take(vtr::gpio::static_index<N>{}), with);
  }
  vtr::gpio::result<pin<vtr::gpio::dynamic_index>>
  take_input(std::uint32_t number, vtr::gpio::pull with = vtr::gpio::pull::leave) noexcept {
    return as_input(take(vtr::gpio::dynamic_index{number}), with);
  }
  [[nodiscard]] bool taken(std::uint32_t number) const noexcept { return claims_.taken(number); }

  // io::event_source: reports what the pins that are waited for have seen, and resumes who
  // waited for it. True if it resumed a task.
  bool poll() noexcept;

private:
  // Bits of a pin in INTR and its kin (gpio_event), for eight pins.
  static constexpr std::uint32_t all_levels = 0x3333'3333u, all_edges = 0xcccc'ccccu;
  static constexpr std::uint32_t eights = count / 8;

  template <vtr::gpio::pin_index I>
  vtr::gpio::result<pin<I>> take(I index) noexcept {
    if constexpr (I::is_static) {
      if (const auto got = claims_.template claim_static<I::value()>(); !got)
        return std::unexpected(got.error());
    } else {
      if (const auto got = claims_.claim(index.value()); !got) // NOLINT(value-call)
        return std::unexpected(got.error());
    }
    return pin<I>(this, index);
  }
  template <class P>
  P as_output(P taken, bool level) noexcept {
    if (taken) {
      const std::uint32_t n = taken->index().value(); // NOLINT(value-call)
      pad_config pad;
      pad.pull_mode = pull_of(n);
      (void)gpio_.output(n, level, pad);
    }
    return taken;
  }
  template <class P>
  P as_input(P taken, vtr::gpio::pull with) noexcept {
    if (taken) {
      const std::uint32_t n = taken->index().value(); // NOLINT(value-call)
      (void)gpio_.input(n, with == vtr::gpio::pull::up     ? pull::up
                           : with == vtr::gpio::pull::down ? pull::down
                           : with == vtr::gpio::pull::none ? pull::none
                                                           : pull_of(n));
    }
    return taken;
  }
  // The pull that the pin's pad has now.
  pull pull_of(std::uint32_t n) noexcept {
    const auto pad = gpio_.blocks().pads.template read<std::uint32_t>(gpio_regs::pad(n));
    const bool up = (pad & gpio_regs::pad_pue) != 0, down = (pad & gpio_regs::pad_pde) != 0;
    return up && down ? pull::keeper : up ? pull::up : down ? pull::down : pull::none;
  }
  void give_back(std::uint32_t n) noexcept;

  // Which of the pin's events interrupt, and so are looked at by poll().
  void listen(std::uint32_t n, std::uint32_t events) noexcept {
    const std::uint32_t bits = events << (4 * (n % 8));
    listening_[n / 8] |= bits;
    io_write(gpio_regs::proc0_inte0 + 4 * (n / 8) + alias_set, bits);
  }
  void ignore(std::uint32_t n, std::uint32_t events) noexcept {
    const std::uint32_t bits = events << (4 * (n % 8));
    listening_[n / 8] &= ~bits;
    io_write(gpio_regs::proc0_inte0 + 4 * (n / 8) + alias_clr, bits);
  }
  void io_write(std::uint32_t offset, std::uint32_t value) noexcept {
    gpio_.blocks().io.template write<std::uint32_t>(offset, value);
  }
  void arm(std::uint32_t n, vtr::gpio::edge edges) noexcept;

  // What vtr/gpio/level.hpp's awaiter calls.
  vtr::gpio::level_waiters<gpio_bank>& level_waits() noexcept { return level_waits_; }
  vtr::gpio::result<bool> level_now(std::uint32_t n) noexcept { return gpio_.read(n); }
  void begin_level_wait(std::uint32_t n, bool level) noexcept {
    listen(n, level ? level_high : level_low);
  }
  void end_level_wait(std::uint32_t n) noexcept { ignore(n, level_low | level_high); }

  gpio<B> gpio_;
  vtr::gpio::claims<count> claims_;
  std::array<std::uint32_t, eights> listening_{}; // what INTE holds for this bank's pins
  std::array<vtr::gpio::edge_latch, count> latches_{};
  vtr::gpio::level_waiters<gpio_bank> level_waits_;
};

template <regs::bus B>
void gpio_bank<B>::arm(std::uint32_t number, vtr::gpio::edge edges) noexcept {
  using vtr::gpio::edge;
  ignore(number, edge_low | edge_high);
  // An edge from before is forgotten; one from now on is latched again.
  io_write(gpio_regs::intr0 + 4 * (number / 8),
           std::uint32_t{edge_low | edge_high} << (4 * (number % 8)));
  latches_[number].arm(edges);
  if (edges != edge::none)
    listen(number, edges == edge::rising    ? edge_high
                   : edges == edge::falling ? edge_low
                                            : edge_low | edge_high);
}

template <regs::bus B>
void gpio_bank<B>::give_back(std::uint32_t number) noexcept {
  arm(number, vtr::gpio::edge::none);
  if (auto* const waiter = level_waits_.find(number); waiter != nullptr) {
    end_level_wait(number);
    waiter->settle(std::unexpected(vtr::gpio::error::disarmed)); // the next poll resumes it
  }
  (void)gpio_.release(number, pull_of(number));
  claims_.release(number);
}

template <regs::bus B>
bool gpio_bank<B>::poll() noexcept {
  using vtr::gpio::edge;
  bool any = false;
  for (std::uint32_t i = 0; i < eights; ++i) {
    if (listening_[i] == 0)
      continue;
    const std::uint32_t seen =
        gpio_.blocks().io.template read<std::uint32_t>(gpio_regs::proc0_ints0 + 4 * i) &
        listening_[i];
    if ((seen & all_edges) != 0)
      io_write(gpio_regs::intr0 + 4 * i, seen & all_edges);
    for (std::uint32_t rest = seen; rest != 0;) {
      const auto at = static_cast<std::uint32_t>(__builtin_ctz(rest)) / 4;
      const std::uint32_t events = (rest >> (4 * at)) & 0xfu, n = 8 * i + at;
      rest &= ~(0xfu << (4 * at));
      latches_[n].deliver(((events & edge_high) != 0 ? edge::rising : edge::none) |
                          ((events & edge_low) != 0 ? edge::falling : edge::none));
      if ((events & (level_low | level_high)) != 0) {
        end_level_wait(n); // now: a task resumed below may begin a wait for the other level
        level_waits_.find(n)->settle({});
      }
    }
  }
  for (auto& latch : latches_)
    any = latch.service() || any;
  return level_waits_.service() || any;
}

} // namespace vtr::rp2350
