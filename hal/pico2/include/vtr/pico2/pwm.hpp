// A pin of a Pico 2 that switches on and off by itself, some thousand times a second: a fan's
// speed, a lamp's brightness, a servo's angle, a tone. `pwm<16>` (decision 0276).
//
//   static pico::computer computer(pico::pwm<16>);
//   auto [fan] = computer.start();
//   const auto set = co_await fan.apply(vtr::pwm::duty(25'000, 0.30)); // 25 kHz, 30 % of it high
//
// The list also says what the pin does when nobody decides (rest.hpp), that is until the first
// `apply` and after the program's end:
//
//   pwm<16>             low: a lamp or a heater is off
//   pwm<16, high>       high
//   pwm<16, inverted>   for a wire that is turned round on its way, as by a transistor that
//                       pulls it low while the pin is high. What is asked for is then what the
//                       far end gets, which is high when nobody decides: a fan with four wires
//                       turns at full speed. It is so too while the board has no power or is in
//                       its reset, so nothing that must be off belongs at such a wire
//
// **It goes on by itself when the program stands still.** For something that must not go on as
// it was, put a `watchdog` in the list too (watchdog.hpp).
//
// The chip has eight counters with two outputs each. GPIO 16 and 17 are the two of one, 18 and 19
// of the next, and so on. **Two outputs of one counter have one period**: while one is enabled,
// `apply` with another period is `unsupported` at the other. GPIO n and n + 16 are the same
// output, and one list cannot have both.
//
// Periods go from 27 nanoseconds to 111 milliseconds. One of up to 437 microseconds is a whole
// number of the processor's clock cycles, of 6.7 nanoseconds each.
#pragma once

#include <cstdint>
#include <type_traits>
#include <utility>
#include <vtr/pico2/basic_computer.hpp>
#include <vtr/pico2/parts.hpp>
#include <vtr/pico2/pins.hpp>
#include <vtr/pwm/inverted.hpp>
#include <vtr/pwm/pwm.hpp>
#include <vtr/pwm/say.hpp> // IWYU pragma: export
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/pwm.hpp>
#include <vtr/rp2350/rp2350.hpp>

namespace vtr::pico2 {

// What lies between a pin and the part that it drives.
enum class wire : bool { straight, inverted };
inline constexpr wire inverted = wire::inverted;

namespace detail {
// One counter, for the parts that are its outputs.
template <class Chip, unsigned Slice>
struct pwm_counter : rp2350::pwm_slice<typename Chip::registers> {
  explicit pwm_counter(const Chip& chip) noexcept
      : rp2350::pwm_slice<typename Chip::registers>(chip.at(rp2350::base::pwm), Slice,
                                                    processor_hz) {}
};
} // namespace detail

// The type of `pwm<16>`. `As` is `low` or `high`, the pin's level at rest, or `inverted`.
template <unsigned Pin, auto As>
struct pwm_t : wiring {
  static_assert(std::is_same_v<decltype(As), level> || std::is_same_v<decltype(As), wire>,
                "after its pin a pwm takes low, high or inverted");
  static constexpr unsigned slice = rp2350::pwm_slice_of(Pin), output = rp2350::pwm_output_of(Pin);
  static constexpr std::uint64_t pins = pin_bit<Pin>();
  static constexpr bool is_high = [] {
    if constexpr (std::is_same_v<decltype(As), level>)
      return As == level::high;
    return false;
  }();
  static constexpr bool is_inverted = [] {
    if constexpr (std::is_same_v<decltype(As), wire>)
      return As == wire::inverted;
    return false;
  }();
  static constexpr std::uint32_t drives = pins, rests_high = is_high ? pins : 0;
  static constexpr std::uint32_t shared = rp2350::reset_bit(rp2350::block_reset::pwm);
  static constexpr std::uint32_t channels = 1u << (2 * slice + output);
  static constexpr std::uint64_t interrupts = std::uint64_t{1} << rp2350::pwm_interrupt_line;
  template <class Chip>
  using common = detail::pwm_counter<Chip, slice>;

  template <class Chip>
  using pin_type = typename common<Chip>::channel;
  template <class Chip>
  using channel_type =
      std::conditional_t<is_inverted, vtr::pwm::inverted<pin_type<Chip>>, pin_type<Chip>>;

  // What start() gives for it: a pwm::channel.
  template <class Chip>
  class part : public channel_type<Chip> {
  public:
    explicit part(const Chip& chip) noexcept : channel_type<Chip>(pin_type<Chip>()), chip_(chip) {}

    // For the computer only (parts.hpp).
    static void first() noexcept {}
    template <class... Wires>
    void start(basic_computer<Chip, Wires...>& computer) noexcept {
      if (auto pin = computer.template common<common<Chip>>().attach(
              output, is_high ? vtr::pwm::polarity::inverted : vtr::pwm::polarity::normal))
        static_cast<channel_type<Chip>&>(*this) = channel_type<Chip>(*std::move(pin));
      rp2350::pad_config pad;
      pad.pull_mode = rp2350::pull::none;
      pad.input = false;
      (void)detail::gpio_of(chip_).configure(Pin, rp2350::function::pwm,
                                             pad); // a pin that is there
    }
    static bool poll() noexcept { return false; } // its counter does it
    void stop() noexcept {
      static_cast<channel_type<Chip>&>(*this) = channel_type<Chip>(pin_type<Chip>());
    }

  private:
    [[no_unique_address]] Chip chip_;
  };
};
template <unsigned Pin, auto As = level::low>
inline constexpr pwm_t<Pin, As> pwm{};

} // namespace vtr::pico2
