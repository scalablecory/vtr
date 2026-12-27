// Room for an effect that makes something louder: all of the sound is turned down in front of
// it, so that what comes out stays below full scale (decision 0264).
//
//   chain safe{stereo(48000), with_room(low_shelf(80_Hz, 9_dB))};
//   chain loud{stereo(48000), with_room(low_shelf(80_Hz, 9_dB), remembers{}), limiter{}};
//
// The first leaves as much as the effect can ever need, here 9 dB, so the voices are 9 dB softer.
// Music seldom needs all of that. The other ways listen to what comes out, and leave less. Then
// something can go over full scale for a while, so a chain does not compile without a `limiter`
// behind them, or the word `limited_behind{}`: what plays the chain limits.
//
// | way | leaves at first, and after a pause | when more is needed |
// |---|---|---|
// | `full{}`, or none | all that the effect can need | it does not listen |
// | `remembers{}` | what the last hour needed and 1 dB | all of the sound sinks |
// | `sinks{}` | two thirds of what it can need | all of the sound sinks |
// | `gives_way{}` | two thirds of what it can need | the sound sinks, the effect gets weaker |
//
// They make room at 1 dB a second, and never more than the effect can need. While something
// plays, none ever makes the sound louder by itself: that would be heard as pumping. After a
// pause, two seconds below -60 dB, each begins again. A turn of a knob of the effect is none, and
// another way begins at once.
#pragma once
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>
#include <vtr/audio/chain.hpp>
#include <vtr/audio/effects.hpp>

namespace vtr::audio {
// What an effect can need at most, for the sound of any song: how much louder than before the
// loudest pitch comes out, 0 dB or more. An effect of another library has a function of this name
// beside it, as `contour::room`. A shelf with a `sharpness` above 0.7 needs more than its `by`.
template <std::size_t Sections>
[[nodiscard]] decibels room(const filter<Sections>& how) noexcept;
// The same filter with a boost that is smaller by `less`, 0 dB at last. One that does not boost
// stays as it is. `gives_way` asks for it.
template <std::size_t Sections>
[[nodiscard]] constexpr filter<Sections> with_less(filter<Sections> how, decibels less) noexcept {
  if (how.by.value > 0 && less.value > 0)
    how.by = decibels(how.by.value > less.value ? how.by.value - less.value : 0);
  return how;
}

// How fast room is made while something goes over full scale, in decibels a second: by all of the
// sound, which sinks, and by the effect, which gets weaker.
struct giving {
  double sinks = 0, shrinks = 0;
};
// A way to leave room: a small description with one function, or two. A program may bring its
// own.
//
//   decibels begins(decibels full, std::optional<decibels> needed) const noexcept
//       how much it leaves at first, and again after each pause. `full` is what the effect can
//       need with its knobs of now, and `needed` what the last hour did, if that is known.
//       What it says is taken from 0 to `full`.
//   giving when_over() const noexcept
//       only for a way that listens: what it does about a sound that goes over full scale.
template <class Way>
concept leaves_room = std::equality_comparable<Way> && std::default_initializable<Way> &&
                      requires(const Way& how, decibels all, std::optional<decibels> needed) {
                        { how.begins(all, needed) } noexcept -> std::same_as<decibels>;
                      };
// A way with the second function: the part hears what comes out only for such a one.
template <class Way>
concept listens_for_room = leaves_room<Way> && requires(const Way& how) {
  { how.when_over() } noexcept -> std::same_as<giving>;
};

// The four ways of the table above. Always the whole room: no steady tone goes over.
struct full {
  friend constexpr bool operator==(const full&, const full&) = default;
  static constexpr decibels begins(decibels all, std::optional<decibels>) noexcept { return all; }
};
// Learns from what was played: soft until the first pause, and louder after it.
struct remembers {
  // `needed()` of an earlier time, which the program kept. Read when the chain is made, and
  // never by `set`: two that differ in it alone are the same way.
  std::optional<decibels> needed{};
  friend constexpr bool operator==(const remembers&, const remembers&) noexcept { return true; }
  static constexpr decibels begins(decibels all, std::optional<decibels> before) noexcept {
    return before ? *before + decibels(1) : all;
  }
  static constexpr giving when_over() noexcept { return {.sinks = 1}; }
};
// Begins louder, and a loud song gets a little softer while it plays.
struct sinks {
  friend constexpr bool operator==(const sinks&, const sinks&) = default;
  static constexpr decibels begins(decibels all, std::optional<decibels>) noexcept {
    return decibels(all.value * 2 / 3);
  }
  static constexpr giving when_over() noexcept { return {.sinks = 1}; }
};
// The same, but the effect pays for half of it. Its effect needs a function `with_less`.
struct gives_way {
  friend constexpr bool operator==(const gives_way&, const gives_way&) = default;
  static constexpr decibels begins(decibels all, std::optional<decibels> before) noexcept {
    return sinks::begins(all, before);
  }
  static constexpr giving when_over() noexcept { return {.sinks = 0.5, .shrinks = 0.5}; }
};

// The four as a setting that is turned while the sound plays, for a program whose listener
// chooses. A number that is none of them is `full`.
enum class way : std::uint8_t { full, remembers, sinks, gives_way };
inline constexpr std::array<std::string_view, 4> way_names{"full", "remembers", "sinks",
                                                           "gives way"};
// The way that is any of the four. Its code is that of all of them.
struct chosen {
  way which = way::full;
  std::optional<decibels> needed{}; // as in `remembers`
  friend constexpr bool operator==(const chosen& a, const chosen& b) noexcept {
    return a.which == b.which;
  }
  [[nodiscard]] constexpr decibels begins(decibels all,
                                          std::optional<decibels> before) const noexcept {
    return which == way::remembers   ? remembers::begins(all, before)
           : which == way::sinks     ? sinks::begins(all, before)
           : which == way::gives_way ? gives_way::begins(all, before)
                                     : all;
  }
  [[nodiscard]] constexpr giving when_over() const noexcept {
    return which == way::remembers   ? remembers::when_over()
           : which == way::sinks     ? sinks::when_over()
           : which == way::gives_way ? gives_way::when_over()
                                     : giving{};
  }
};

// Who keeps the peaks that a way lets through below full scale: a `limiter` later in the chain.
struct limited_here {
  friend constexpr bool operator==(limited_here, limited_here) = default;
};
// Or something behind the chain, as Windows does for its outputs.
struct limited_behind {
  friend constexpr bool operator==(limited_behind, limited_behind) = default;
};

// An effect that `with_room` takes.
template <class Effect>
concept needs_room = described<Effect> && requires(const Effect& how) {
  { room(how) } -> std::same_as<decibels>;
};
// One that a way may make weaker. Of another, a way of the program's own gets no room by that.
template <class Effect>
concept can_have_less = needs_room<Effect> && requires(const Effect& how) {
  { with_less(how, decibels(1)) } -> std::same_as<Effect>;
};

// The room of now, for a display: `sound.running<0>().now()`, for an effect that is the first of
// its chain. `needed()` beside it is the number to keep for the next start.
struct room_left {
  decibels left;                  // how far all of the sound is turned down
  std::optional<decibels> needed; // the most that the last hour of sound needed. Not known until
                                  // a minute of it was heard, and never with `full{}`
  decibels less;                  // by how much the effect is weaker than it was set
};

namespace detail {
template <class Effect, class Way, unsigned Room>
class running_room;
} // namespace detail

// The description of an effect with its room; `with_room` makes one. For `chain::set` it is made
// again, with other knobs, another way or both.
template <class Effect, class Way, class Behind>
struct roomy {
  Effect effect;
  [[no_unique_address]] Way way{};
  [[no_unique_address]] Behind behind{};

  static constexpr bool goes_over = listens_for_room<Way> && std::same_as<Behind, limited_here>;
  friend constexpr bool operator==(const roomy&, const roomy&) = default;
  [[nodiscard]] constexpr const char* name() const noexcept { return effect.name(); }
  // A refusal is about this one.
  [[nodiscard]] constexpr const Effect& held() const noexcept { return effect; }
  template <unsigned Room>
  using running = detail::running_room<Effect, Way, Room>;
};

// The effect with room in front of it, for a chain. The effect has no delay and listens to no
// other sound.
template <described Effect, leaves_room Way = full, class Behind = limited_here>
[[nodiscard]] constexpr auto with_room(Effect effect, Way way = {}, Behind behind = {}) noexcept {
  static_assert(needs_room<Effect>,
                "with_room asks how much an effect can need: give it a function "
                "`audio::decibels room(const Effect&)` in its own namespace");
  static_assert(std::same_as<Behind, limited_here> || std::same_as<Behind, limited_behind>,
                "the third is limited_behind{}, or nothing");
  static_assert(can_have_less<Effect> ||
                    !(std::same_as<Way, gives_way> || std::same_as<Way, chosen>),
                "gives_way makes the effect weaker: give it a function "
                "`Effect with_less(Effect, audio::decibels)` in its own namespace");
  return roomy<Effect, Way, Behind>{effect, way, behind};
}

// What a whole sound in memory needs for this effect, 0 dB or more. Such a sound can be heard
// first, so no way has to learn anything:
//
//   if (const auto needed = needed_by(song, bass))
//     apply(song, gain(-*needed), bass);
//
// It takes as long as `apply`, so it is not for the audio thread. The refusal is that of the
// chain. Throws only what copying the effect throws.
template <whole_sound Sound, needs_room Effect>
[[nodiscard]] std::expected<decibels, refusal> needed_by(const Sound& sound, const Effect& effect);
} // namespace vtr::audio

#include <vtr/audio/detail/running_room.hpp>
