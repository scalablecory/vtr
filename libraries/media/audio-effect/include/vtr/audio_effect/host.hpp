// For a library that brings effects into a system, as `audio-effect-windows` does: an effect as
// code that is compiled once for all effects sees it, a table of numbers and functions.
// `table_of<Effect>` makes one, and VTR_AUDIO_EFFECT (effect.hpp) makes it `the_effect`. Who
// writes or plays an effect needs none of this.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/audio_effect/detail/id.hpp>
#include <vtr/audio_effect/knobs.hpp>
#include <vtr/audio_effect/running.hpp>

namespace vtr::audio_effect::host {
using detail::id_of;    // the 16 bytes of an effect's id
using detail::knobs_of; // its knobs, none if it names none
using detail::read_id;  // those 16 bytes from a text, or nothing

// One knob, as a number.
struct dial {
  std::string_view name;
  double least, most, first; // `first` is where it stands at first
  bool is_switch;            // 0 or 1
  unsigned place;            // where a system stores it, from 0, behind the retired knobs
  std::span<const std::string_view> names{}; // of a choice, whose number is a place in it
};
// Where everything stands: `knobs` has as many numbers as the effect has dials.
struct standing {
  bool on = true;
  double strength = 1;
  std::span<const double> knobs;
  std::optional<audio::decibels> needed{}; // for `make`, as `running`'s constructor has it
};

// `room` is memory of `bytes` and `align` that the caller has: `make` puts the effect there,
// `end` takes it away, and between them the other calls keep to the threads of `running`.
struct table {
  audio_effect::about about;
  std::array<std::uint8_t, 16> id;
  std::uint16_t major, minor; // the version
  std::span<const dial> dials;
  std::size_t bytes, align; // of a `running<Effect>`
  void (*make)(void* room, audio::form, const standing&);
  void (*end)(void* room) noexcept;
  const audio::refusal* (*refused)(const void* room) noexcept;
  std::size_t (*delay)(const void* room) noexcept;
  bool (*process)(void* room, std::span<float>, bool silent) noexcept;
  std::optional<audio::refusal> (*turn)(void* room, const standing&);
  std::optional<room_now> (*now)(const void* room) noexcept;
};

// What `table_of<Effect>` points to.
template <class Effect>
struct functions {
  using runs = running<Effect>;
  static positions<Effect> where(const standing& from) {
    positions<Effect> to{.strength = from.strength, .on = from.on};
    std::size_t i = 0;
    for (const auto& each : knobs_of<Effect>())
      each.put(to.knobs, from.knobs[i++]);
    return to;
  }
  static runs& at(void* room) noexcept { return *std::launder(static_cast<runs*>(room)); }
  static const runs& at(const void* room) noexcept {
    return *std::launder(static_cast<const runs*>(room));
  }
  static void make(void* room, audio::form like, const standing& first) {
    new (room) runs(like, where(first), first.needed);
  }
  static std::optional<room_now> now(const void* room) noexcept { return at(room).room(); }
  static void end(void* room) noexcept { at(room).~runs(); }
  static const audio::refusal* refused(const void* room) noexcept { return at(room).refused(); }
  static std::size_t delay(const void* room) noexcept { return at(room).delay(); }
  static bool process(void* room, std::span<float> block, bool silent) noexcept {
    return at(room).process(block, silent);
  }
  static std::optional<audio::refusal> turn(void* room, const standing& to) {
    return at(room).turn(where(to));
  }
};

template <class Effect>
inline constexpr auto dials_of = [] {
  constexpr auto all = knobs_of<Effect>();
  std::array<dial, all.size()> made{};
  for (std::size_t i = 0; i < all.size(); ++i)
    made[i] = {.name = all[i].name,
               .least = all[i].least,
               .most = all[i].most,
               .first = all[i].get(Effect{}),
               .is_switch = all[i].on != nullptr,
               .place = detail::retired_knobs_of<Effect>() + static_cast<unsigned>(i),
               .names = all[i].names};
  return made;
}();

template <class Effect>
constexpr table table_of(std::uint16_t major, std::uint16_t minor) {
  using all = functions<Effect>;
  return {.about = Effect::about,
          .id = id_of<Effect>(),
          .major = major,
          .minor = minor,
          .dials = dials_of<Effect>,
          .bytes = sizeof(running<Effect>),
          .align = alignof(running<Effect>),
          .make = all::make,
          .end = all::end,
          .refused = all::refused,
          .delay = all::delay,
          .process = all::process,
          .turn = all::turn,
          .now = all::now};
}

// The effect of this program or DLL. VTR_AUDIO_EFFECT defines it.
extern const table the_effect;
} // namespace vtr::audio_effect::host
