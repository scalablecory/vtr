// The sentences of a `refusal`, put together without a library's formatting, so that an
// image without an operating system has them too.
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/audio/effects.hpp>
#include <vtr/audio/error.hpp>
#include <vtr/fmath/fmath.hpp>

namespace vtr::audio::detail {
// Writes text into a `refusal`, as much as there is room for; the last byte stays zero.
class words {
public:
  explicit words(std::span<char> room) noexcept : room_(room) {}
  words& operator<<(const char* text) noexcept {
    for (; *text != 0 && at_ + 1 < room_.size(); ++text)
      room_[at_++] = *text;
    return *this;
  }
  // A number with two decimals at most: 8000, 3400.5. Larger ones than 10^15, and what is no
  // number, are not said.
  words& operator<<(double number) noexcept {
    if (!(number >= 0 && number < 1e15))
      return *this << (number > 0 ? "a great many" : "no");
    const auto cents = static_cast<std::uint64_t>(number * 100 + 0.5);
    put(cents / 100);
    if (cents % 100 == 0)
      return *this;
    const char text[]{'.', digit(cents / 10), cents % 10 == 0 ? '\0' : digit(cents), '\0'};
    return *this << text;
  }

private:
  static char digit(std::uint64_t value) noexcept { return static_cast<char>('0' + value % 10); }
  void put(std::uint64_t value) noexcept {
    if (value > 9)
      put(value / 10);
    const char text[]{digit(value), '\0'};
    *this << text;
  }
  std::span<char> room_;
  std::size_t at_ = 0;
};

// Why a sound of this form can have no chain at all.
inline refusal refuse(error why, form like, unsigned room) noexcept {
  refusal made{.why = why};
  words say(made.text);
  if (why == error::channels && like.channels > room)
    say << "this sound has " << static_cast<double>(like.channels)
        << " channels, and there is room for " << static_cast<double>(room);
  else if (why == error::channels)
    say << "this sound has no channels";
  else
    say << describe(why);
  return made;
}

// Why it cannot have this effect.
template <class Effect>
refusal refuse(error why, form like, const Effect& how, unsigned place) noexcept {
  if constexpr (requires { how.held(); }) // an effect around another one, which is refused
    return refuse(why, like, how.held(), place);
  refusal made{.why = why, .place = place};
  words say(made.text);
  if constexpr (requires { how.rates(); }) { // an effect that does not run at every rate
    if (why == error::rate) {
      say << "the " << how.name() << " needs " << how.rates()
          << " samples a second, and this sound has " << like.rate;
      return made;
    }
  }
  if constexpr (requires { how.at.value; }) {
    if (why == error::pitch) {
      say << "the " << how.name() << " at " << how.at.value << " Hz needs more than "
          << 2 * how.at.value << " samples a second, and this sound has " << like.rate;
      return made;
    }
    if (how.at.value > 0) {
      say << "the " << how.name() << " at " << how.at.value
          << " Hz has a setting that is out of its range";
      return made;
    }
  }
  say << "the " << how.name() << " has a setting that is out of its range";
  return made;
}
} // namespace vtr::audio::detail
