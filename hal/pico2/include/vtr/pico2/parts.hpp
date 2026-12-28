// The list of what a program uses of its Pico 2, and what the compiler checks in it (decision
// 0276). For those who write a part; a program needs computer.hpp alone.
//
// A part is named by a value whose type is a `wiring`:
//
//   struct my_part_t : wiring {
//     static constexpr std::uint64_t pins = pin_bit<17>(); // it has them to itself
//     static constexpr std::uint32_t blocks = ...;         // and these, as bits of RESETS
//     template <class Chip> class part { ... };            // what the program gets
//   };
//
// The part is made before the chip runs: its constructor touches no register. Then:
//
//   part(const Chip&)     the chip's registers are `chip.at(address)`
//   first() noexcept      a start begins: the last moment before the blocks are reset. The chip
//                         may be as an earlier start that failed has left it
//   start(computer&)      everything runs. Throws when it does not start. It leaves a pin that
//                         the part drives at the level that `rests_high` says
//   poll() noexcept       in each round of the loop. True when it resumed a task
//   stop() noexcept       the end, also when start() of this part or of another one threw, so it
//                         may come without a start(). After it the chip uses none of the part's
//                         memory
//   woke() noexcept       if the part has it: the processor has slept, so the time since the last
//                         poll() was not one in which the program computed
//
// What several parts have in common (the counter behind two PWM pins) is a type that each of
// them names as `common`, made of the same Chip, with a poll() and a stop() of its own. The
// computer has one of each type, polls it after the parts and stops it after them. A part takes
// it in its start(), as `computer.template common<T>()`. When it has something to do at a time
// that no interrupt tells, a `next_deadline()` ends the processor's sleep then.
#pragma once

#include <cstdint>
#include <type_traits>

namespace vtr::pico2 {

// GPIO 0 to 29; not all of them are on the board's edge.
inline constexpr unsigned pin_count = 30;
template <unsigned Pin>
consteval std::uint64_t pin_bit() {
  static_assert(Pin < pin_count, "a Pico 2 has GPIO 0 to 29");
  return std::uint64_t{1} << Pin;
}

// What a part takes, each nothing unless it says otherwise.
struct wiring {
  static constexpr std::uint64_t pins = 0;       // GPIOs that are its own
  static constexpr std::uint32_t drives = 0;     // those that it drives to a level (rest.hpp)
  static constexpr std::uint32_t rests_high = 0; // and of these, those that are high at rest
  static constexpr std::uint32_t blocks = 0;     // blocks of the chip that are its own (RESETS)
  static constexpr std::uint32_t shared = 0;     // blocks that several parts may use
  static constexpr std::uint32_t channels = 0;   // PWM outputs: bit 2 * slice, + 1 for B
  static constexpr std::uint64_t interrupts = 0; // the lines that end the processor's sleep
  // It is started before the others, so that it can say why one of them does not start.
  static constexpr bool speaks = false;
  static constexpr bool sounds = false; // it has PIO0 and DMA channels 0 and 1 (i2s.hpp)
  template <class Chip>
  using common = void; // nothing in common with another part
};

namespace detail {
// Types, each of them once and none of them void.
template <class... T>
struct type_set {};
template <class... T, class Next>
consteval auto operator+(type_set<T...>, std::type_identity<Next>) {
  if constexpr (std::is_void_v<Next> || (std::is_same_v<Next, T> || ...))
    return type_set<T...>{};
  else
    return type_set<T..., Next>{};
}
template <class... T>
using set_of = decltype((type_set<>{} + ... + std::type_identity<T>{}));

template <class... Mask>
consteval bool apart(Mask... masks) {
  [[maybe_unused]] std::uint64_t all = 0;
  bool good = true;
  ((good = good && (all & masks) == 0, all |= masks), ...);
  return good;
}
// Two would each take `say` for themselves (text_sink.hpp).
template <class... W>
consteval bool one_speaks() {
  return (0 + ... + (W::speaks ? 1 : 0)) <= 1;
}
template <class... W>
consteval bool one_sounds() {
  return (0 + ... + (W::sounds ? 1 : 0)) <= 1;
}
template <class... W>
consteval bool check_apart() {
  static_assert(one_speaks<W...>(), "a list has one text at the most: `say` goes to one pin");
  static_assert(one_sounds<W...>(),
                "a list has one i2s_out at the most: it takes PIO0 and DMA channels 0 and 1");
  static_assert(apart(W::pins...), "a pin is in the list twice");
  static_assert(apart(W::blocks...),
                "two parts of the list need the same block of the chip: other pins have another");
  static_assert(apart(W::channels...),
                "two PWM pins of the list are the same output of the chip: take another pin");
  static_assert(std::is_same_v<set_of<W...>, type_set<W...>>, "a part is in the list twice");
  return true;
}
} // namespace detail

// A list to give to a computer, for a program that runs on the board and in a test:
//
//   constexpr pico::parts wires(pico::output<17>, pico::input<4>);
template <class... W>
struct parts {
  constexpr explicit parts(W...) noexcept {}
};

} // namespace vtr::pico2
