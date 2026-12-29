// A Pico 2 as one object, over any chip that has its registers: the real one (computer.hpp) or
// a simulated one (testing/sim_pico.hpp). computer.hpp says how it is used.
#pragma once

#include <cstdint>
#include <tuple>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/pico2/parts.hpp>
#include <vtr/pico2/rest.hpp>
#include <vtr/pico2/start_error.hpp>
#include <vtr/rp2350/clocks.hpp>
#include <vtr/rp2350/rp2350.hpp>
#include <vtr/rp2350/timer.hpp>
#include <vtr/rp2350/timer_clock.hpp>
#include <vtr/time/time.hpp>

namespace vtr::pico2 {

// What a started Pico 2 runs at.
inline constexpr std::uint32_t processor_hz = 150'000'000;
static_assert(rp2350::plan_12mhz.sys_hz() == processor_hz);

// The processor's interrupt controller: a bit per line, 32 to a register.
namespace nvic {
inline constexpr std::uintptr_t base = 0xe000e100;
inline constexpr std::uint32_t enable = 0x000, disable = 0x080, clear_pending = 0x180;
} // namespace nvic

namespace detail {
template <class Chip, class W>
struct leaf {
  explicit leaf(const Chip& chip) noexcept : it(chip) {}
  [[no_unique_address]] typename W::template part<Chip> it;
};
// The parts side by side. No two are of one type: they would share their pins.
template <class Chip, class... W>
struct leaves : leaf<Chip, W>... {
  explicit leaves(const Chip& chip) noexcept : leaf<Chip, W>(chip)... {}
};
// What parts have in common, one of each type.
template <class Chip, class Set>
struct commons;
template <class Chip, class... T>
struct commons<Chip, type_set<T...>> : T... {
  explicit commons([[maybe_unused]] const Chip& chip) noexcept : T(chip)... {}
  bool poll() noexcept {
    bool any = false;
    ((any = T::poll() || any), ...);
    return any;
  }
  void stop() noexcept { (T::stop(), ...); }
  // `until`, or sooner when one of them has something to do that no interrupt tells.
  [[nodiscard]] time::instant at_most(time::instant until) const noexcept {
    ((until = sooner<T>(until)), ...);
    return until;
  }

private:
  template <class One>
  [[nodiscard]] time::instant sooner(time::instant until) const noexcept {
    if constexpr (requires(const One& one) { one.next_deadline(); })
      if (const time::instant due = One::next_deadline(); due < until)
        return due;
    return until;
  }
};
struct made {}; // the constructor that the two public ones share
} // namespace detail

// `Chip` is copied into each part. It has
//   registers, at(address)   the registers of the block at `address`
//   mask_interrupts()        from now on no interrupt is taken; one that is enabled still ends
//                            a sleep
//   sleep()                  until an enabled interrupt is pending, or was before the call
//   dma_address(memory, n)   where the chip's DMA finds these bytes of the program, a 32-bit
//                            number; only for a list with `i2s_out`
//   words()                  a last_words that a restart does not clear, and
//   go_on_after_end(what)    what is called once the program has ended, or null (last_words.hpp);
//                            both only for a list with `usb_text`
template <class Chip, class... Wires>
class basic_computer {
  static_assert(detail::check_apart<Wires...>());

public:
  using registers = typename Chip::registers;

  explicit basic_computer(const Chip& chip, Wires...) noexcept
      : basic_computer(detail::made{}, chip) {}
  basic_computer(const Chip& chip, parts<Wires...>) noexcept
      : basic_computer(detail::made{}, chip) {}
  basic_computer(const basic_computer&) = delete;
  basic_computer& operator=(const basic_computer&) = delete;
  // The end of the parts: the chip uses none of their memory any more. No task may be left.
  ~basic_computer() {
    if (started_)
      stop();
  }

  // Starts the chip and every part, and gives the parts in the order of the list:
  //
  //   auto [lamp, button] = computer.start();
  //
  // Throws an io_failure with a start_error, or what a part throws. The parts that had started
  // are stopped then, and each output has the level of the list. It may be called again after
  // that. Panics when the computer has started.
  auto start() {
    if (started_)
      vtr::panic("pico2: start() of a computer that has started");
    chip_.mask_interrupts();
    begin_chip();
    unfinished begun{this};
    (start_if<Wires::speaks, Wires>(), ...);
    (start_if<!Wires::speaks, Wires>(), ...);
    begun.of = nullptr;
    to_nvic(nvic::enable);
    started_ = true;
    detail::resting = &rest; // from here on the program can write to its pins
    detail::blinks = 0;
    return std::tie(part<Wires>()...);
  }

  // One part by its name: `computer[fan]`, with `constexpr auto fan = pico::output<17>;` in the
  // list. So the name stands beside the pin, and two parts of one kind are not mixed up. Panics
  // before start().
  template <class W>
  auto& operator[](const W&) noexcept {
    if (!started_)
      vtr::panic("pico2: a part before start()");
    return part<W>();
  }

  // The program's timers: `co_await computer.time().sleep_for(...)`. Panics before start().
  [[nodiscard]] exec::executor& time() noexcept {
    if (!started_)
      vtr::panic("pico2: time() before start()");
    return time_;
  }
  // Counts microseconds from start() on, and has a pause that holds the core. Panics before
  // start().
  [[nodiscard]] rp2350::timer_clock<registers>& clock() noexcept {
    if (!started_)
      vtr::panic("pico2: clock() before start()");
    return clock_;
  }

  // Runs one task to its end, with what it starts, and gives back what it returned. The
  // processor sleeps while nothing is to be done. Panics before start(), and when an exception
  // leaves the task.
  template <class T>
  T run(task<T> work) noexcept {
    if (!started_)
      vtr::panic("pico2: run() before start()");
    return exec::run(time_, std::move(work), *this);
  }

  // An io::blocking_event_source, for run() and for a loop of your own.
  bool poll() noexcept {
    bool any = false;
    ((any = part<Wires>().poll() || any), ...);
    return commons_.poll() || any;
  }
  // Sleeps until `until`, or until a part has something, whichever is first; it may return
  // sooner. Interrupts stay masked throughout. So one that comes after the last poll() and
  // before the sleep is pending when the sleep begins, and ends it: none is slept over. No
  // handler runs.
  void wait(time::instant until) noexcept;

  // For parts only (parts.hpp): what they have in common.
  template <class T>
  T& common() noexcept {
    return static_cast<T&>(commons_);
  }

private:
  using commons_type =
      detail::commons<Chip, detail::set_of<typename Wires::template common<Chip>...>>;
  static constexpr unsigned alarm = 0; // of TIMER0, whose interrupts are lines 0 to 3
  static constexpr std::uint64_t lines = ((std::uint64_t{1} << alarm) | ... | Wires::interrupts);
  static constexpr std::uint32_t blocks =
      (rp2350::reset_bit(rp2350::block_reset::timer0) | ... | (Wires::blocks | Wires::shared));
  static constexpr const rp2350::pin_levels& rest =
      detail::listed_levels<(0u | ... | Wires::drives), (0u | ... | Wires::rests_high)>;

  // The parts that started, when a later one threw.
  struct unfinished {
    basic_computer* of;
    ~unfinished() {
      if (of != nullptr)
        of->stop();
    }
  };

  basic_computer(detail::made, const Chip& chip) noexcept
      : chip_(chip), clock_(rp2350::timer<registers>(chip.at(rp2350::base::timer0)), 1'000'000),
        time_(time::clock_ref(clock_)), commons_(chip), parts_(chip) {}

  template <class W>
  auto& part() noexcept {
    return static_cast<detail::leaf<Chip, W>&>(parts_).it;
  }
  template <bool Now, class W>
  void start_if() {
    if constexpr (Now)
      part<W>().start(*this);
  }
  void to_nvic(std::uint32_t what) noexcept {
    auto bus = chip_.at(nvic::base);
    bus.template write<std::uint32_t>(what, static_cast<std::uint32_t>(lines));
    if constexpr ((lines >> 32) != 0)
      bus.template write<std::uint32_t>(what + 4, static_cast<std::uint32_t>(lines >> 32));
  }
  // The pins first: they are the program's own then, and what drove them can stop.
  void stop() noexcept {
    detail::to_rest(chip_, rest);
    detail::resting = nullptr;
    to_nvic(nvic::disable);
    (part<Wires>().stop(), ...);
    commons_.stop();
    started_ = false;
  }
  void begin_chip();

  [[no_unique_address]] Chip chip_;
  rp2350::timer_clock<registers> clock_;
  exec::executor time_;
  [[no_unique_address]] commons_type commons_; // before the parts, which point at it
  detail::leaves<Chip, Wires...> parts_;
  bool started_ = false;
};

template <class Chip, class... Wires>
void basic_computer<Chip, Wires...>::wait(time::instant until) noexcept {
  rp2350::timer<registers> timer(chip_.at(rp2350::base::timer0));
  until = commons_.at_most(until);
  if (until != time::instant::max()) {
    const time::instant from = clock_.now();
    if (until <= from) // instant::min() too, from which nothing can be taken away
      return;
    const std::int64_t left = until.ns - from.ns;
    // An alarm compares 32 bits of the count, so it reaches 35 minutes. It is asked for 16 at
    // most, and the loop calls again.
    constexpr std::uint64_t most_us = 1'000'000'000;
    const std::uint64_t us = static_cast<std::uint64_t>(left) / 1000;
    const auto now = static_cast<std::uint32_t>(timer.count());
    if (timer.arm(alarm, now + static_cast<std::uint32_t>(us < most_us ? us : most_us)) !=
        rp2350::timer<registers>::alarm_state::armed)
      return;
  }
  chip_.sleep();
  const auto tell = [](auto& one) {
    if constexpr (requires { one.woke(); })
      one.woke();
  };
  (tell(part<Wires>()), ...);
  timer.disarm(alarm);
  timer.acknowledge(alarm);
  // A line that is still up is pending again at once: that costs one more round of the loop,
  // and loses nothing.
  to_nvic(nvic::clear_pending);
}

// Pins first, so that an output has its level as soon as may be.
template <class Chip, class... Wires>
void basic_computer<Chip, Wires...>::begin_chip() {
  using namespace rp2350;
  resets<registers> held(chip_.at(base::resets));
  if (!held.release(reset_bit(block_reset::io_bank0) | reset_bit(block_reset::pads_bank0)))
    detail::refuse(start_error::pins);
  detail::to_rest(chip_, rest);
  (part<Wires>().first(), ...);
  clocks<registers> tree(chip_);
  if (const auto settled = tree.start(plan_12mhz); !settled)
    detail::refuse(settled.error() == clock_error::xosc_not_stable ? start_error::crystal
                                                                   : start_error::clocks);
  // Through a reset, whatever ran on the chip before: a debugger can start a program anew.
  if (!held.cycle(blocks))
    detail::refuse(start_error::blocks);
  if (!start_timer_tick(chip_.at(base::ticks), ticks_regs::timer0, plan_12mhz.xin_hz / 1'000'000))
    detail::refuse(start_error::timer);
  timer<registers> counter(chip_.at(base::timer0));
  // A debugger may leave the other core stopped, and the timer would stand still with it.
  counter.run_through_debug();
  counter.set_source(timer<registers>::source::tick);
  counter.enable_interrupt(alarm, true);
}

} // namespace vtr::pico2
