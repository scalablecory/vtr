// What an effect says of itself: its name, and what a listener can turn (decision 0254 items
// 3 and 14). An effect is a struct whose fields are its knobs:
//
//   struct warm {
//     static constexpr vtr::audio_effect::about about{
//         .id = "9d3c...", .name = "Warm", .maker = "Example"};
//     double bass = 3;    // as it stands at first
//     bool gentle = true;
//     static constexpr auto knobs = vtr::audio_effect::knobs(
//         &warm::bass, "bass", 0, 6, &warm::gentle, "gentle");
//     auto effects() const { return std::tuple{...}; } // the parts of an `audio::chain`
//   };
//
// Settings are stored by a knob's place in the list. So once an effect is in use, a new knob
// goes to the end, and none is taken away. When the knobs themselves change (others, or the
// same with another scale), old settings are not to be read as new ones:
//
//     static constexpr unsigned retired_knobs = 3; // all that earlier versions had
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <string_view>
#include <type_traits>

namespace vtr::audio_effect {
// Who an effect is. `id` is a UUID of its own (`uuidgen` makes one): the system and the
// stored settings know the effect by it, so it stays the same from version to version.
struct about {
  const char* id;    // "0b6f7c1e-52a4-4d0e-9d0a-3f1f6a2f8c11"
  const char* name;  // what a listener sees, in UTF-8
  const char* maker; // the same
};

// One knob: a field of the effect, its name, and for a number where its stops are.
template <class Effect>
struct knob {
  double Effect::* number = nullptr; // this field, or
  bool Effect::* on = nullptr;       // this one, or that of `which` and `choose`
  std::string_view name;
  double least = 0, most = 1;
  std::span<const std::string_view> names{}; // what there is to choose from; else empty
  double (*which)(const Effect&) noexcept = nullptr;
  void (*choose)(Effect&, double) noexcept = nullptr;

  // As a number: a switch is 0 or 1, and a choice the place of its name, from 0.
  [[nodiscard]] constexpr double get(const Effect& from) const noexcept {
    return which != nullptr ? which(from) : number != nullptr ? from.*number : from.*on ? 1 : 0;
  }
  // Beyond a stop it stands at the stop; what is no number changes nothing, nor does a choice
  // that is not there.
  constexpr void put(Effect& to, double value) const noexcept {
    if (value != value)
      return;
    if (choose != nullptr) {
      for (std::size_t place = 0; place < names.size(); ++place)
        if (value == static_cast<double>(place))
          choose(to, value);
    } else if (number != nullptr) {
      to.*number = std::clamp(value, least, most);
    } else {
      to.*on = value != 0;
    }
  }
};

namespace detail {
// A field that is an enumeration, by the pointer to it.
template <auto Field>
struct field;
template <class Owner, class Choice, Choice Owner::* Field>
struct field<Field> {
  static_assert(std::is_enum_v<Choice>, "a choice is a field of an enumeration");
  using effect = Owner;
  static constexpr double get(const Owner& from) noexcept {
    return static_cast<double>(from.*Field);
  }
  static constexpr void put(Owner& to, double value) noexcept {
    to.*Field = static_cast<Choice>(static_cast<int>(value));
  }
};
template <class Effect, std::size_t N>
constexpr auto in_front(const knob<Effect>& first, const std::array<knob<Effect>, N>& rest) {
  std::array<knob<Effect>, N + 1> all{first};
  std::ranges::copy(rest, all.begin() + 1);
  return all;
}
// Reads the arguments of `knobs` from the front: a number has two stops, a switch has none.
template <class Effect>
struct knob_list {
  static constexpr std::array<knob<Effect>, 0> read() { return {}; }
  template <class... More>
  static constexpr auto read(bool Effect::* field, std::string_view name, More... more) {
    return in_front({.on = field, .name = name}, read(more...));
  }
  template <class... More>
  static constexpr auto read(double Effect::* field, std::string_view name, double least,
                             double most, More... more) {
    return in_front({.number = field, .name = name, .least = least, .most = most}, read(more...));
  }
  template <class... More>
  static constexpr auto read(const knob<Effect>& made, More... more) {
    return in_front(made, read(more...));
  }
};

template <class Effect>
concept has_knobs = requires { Effect::knobs.size(); };
template <class Effect>
constexpr auto knobs_of() {
  if constexpr (has_knobs<Effect>)
    return Effect::knobs;
  else
    return std::array<knob<Effect>, 0>{};
}
// How many places in the stored settings belong to knobs of earlier versions.
template <class Effect>
constexpr unsigned retired_knobs_of() {
  if constexpr (requires { Effect::retired_knobs; })
    return Effect::retired_knobs;
  else
    return 0;
}
} // namespace detail

// A knob that chooses one of several things by name: the field is an enumeration whose values
// count from 0, and `names` has one for each, in a constant that stays:
//
//   enum class shape { round, square };
//   inline constexpr std::array<std::string_view, 2> shape_names{"round", "square"};
//   ... knobs(&warm::bass, "bass", 0, 6, choice<&warm::form>("form", shape_names));
template <auto Field, std::size_t N>
consteval auto choice(std::string_view name, const std::array<std::string_view, N>& names) {
  using field = detail::field<Field>;
  return knob<typename field::effect>{.name = name,
                                      .least = 0,
                                      .most = static_cast<double>(N) - 1,
                                      .names = names,
                                      .which = field::get,
                                      .choose = field::put};
}

// The list of an effect's knobs: for a number the field, a name and the two stops, for a
// switch the field and a name, and `choice` for one of several names.
template <class Effect, class Field, class... More>
consteval auto knobs(Field Effect::* field, std::string_view name, More... more) {
  return detail::knob_list<Effect>::read(field, name, more...);
}
template <class Effect, class... More>
consteval auto knobs(const knob<Effect>& first, More... more) {
  return detail::knob_list<Effect>::read(first, more...);
}

// Where everything stands that a listener can turn: the effect's own knobs, and what every
// effect has. Off sounds like a strength of 0, and leaves the strength as it is.
template <class Effect>
struct positions {
  Effect knobs{};
  double strength = 1; // 0 is the sound as it came, 1 all of the effect
  bool on = true;

  // The same with each knob between its stops. What is no number stands as at first.
  [[nodiscard]] constexpr positions within_stops() const {
    positions good{.on = on};
    for (const auto& each : detail::knobs_of<Effect>())
      each.put(good.knobs, each.get(knobs));
    if (strength == strength)
      good.strength = std::clamp(strength, 0.0, 1.0);
    return good;
  }
};
} // namespace vtr::audio_effect
