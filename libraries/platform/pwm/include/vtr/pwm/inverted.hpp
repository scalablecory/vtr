// A channel whose wire is turned round on its way (decision 0274): a transistor that pulls the
// line low while the pin is high, or a lamp between the supply and the pin.
//
//   auto fan = pwm::attach_inverted(timer, 0); // `unsupported`, if the timer cannot invert
//   co_await fan->apply(pwm::duty(25'000, 0.30)); // 30 % of each period high at the fan
//
// It is a pwm::channel, in which every waveform is the one at the far end of the wire: what is
// asked for, what `apply` and `quantize` answer, and what `current` says. So a waveform that
// is not enabled keeps the far end low, and with it a fan off.
//
// Until the first `apply` the pin is as `attach` left it. A pin that rests low gives a line
// that is high, which `current` says too.
#pragma once

#include <coroutine>
#include <cstdint>
#include <expected>
#include <utility>
#include <vtr/io/cancel.hpp>
#include <vtr/pwm/pwm.hpp>

namespace vtr::pwm {

// The header comment. Its size is the channel's.
template <channel Channel>
class inverted {
  static constexpr waveform flip(waveform wave) noexcept {
    wave.polarity = wave.polarity == polarity::normal ? polarity::inverted : polarity::normal;
    return wave;
  }
  static constexpr result<waveform> flip(const result<waveform>& got) noexcept {
    if (!got)
      return got;
    return flip(*got);
  }
  using pin_apply = decltype(std::declval<Channel&>().apply(waveform{}, io::cancel_token{}));

  // Awaited where it is made, as the channel's own.
  class apply_awaiter {
  public:
    apply_awaiter(Channel& pin, const waveform& wave, io::cancel_token stop) noexcept
        : pin_(pin.apply(flip(wave), stop)) {}
    bool await_ready() noexcept { return pin_.await_ready(); }
    auto await_suspend(std::coroutine_handle<> waiter) noexcept {
      return pin_.await_suspend(waiter);
    }
    result<waveform> await_resume() noexcept { return flip(pin_.await_resume()); }

  private:
    pin_apply pin_;
  };

public:
  // Takes a channel whose timer can invert: `apply` answers `unsupported` with one that cannot.
  explicit inverted(Channel pin) noexcept : pin_(std::move(pin)) {}

  [[nodiscard]] result<waveform> quantize(const waveform& wave) const noexcept {
    return flip(pin_.quantize(flip(wave)));
  }
  [[nodiscard]] apply_awaiter apply(const waveform& wave, io::cancel_token stop = {}) noexcept {
    return {pin_, wave, stop};
  }
  [[nodiscard]] waveform current() const noexcept { return flip(pin_.current()); }

private:
  Channel pin_;
};

// Channel `index` of `timer`, on a wire that is turned round. The errors are those of
// `attach`, and `unsupported` for a timer that cannot invert, whose channel is then free
// again. Changes nothing at the pin.
template <controller Timer>
[[nodiscard]] result<inverted<typename Timer::channel_type>>
attach_inverted(Timer& timer, std::uint32_t index) noexcept {
  auto pin = timer.attach(index);
  if (!pin)
    return std::unexpected(pin.error());
  if (const auto can = pin->quantize({.polarity = polarity::inverted}); !can)
    return std::unexpected(can.error());
  return inverted<typename Timer::channel_type>(std::move(*pin));
}

} // namespace vtr::pwm
