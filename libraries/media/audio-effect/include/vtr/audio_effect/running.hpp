// An effect at work on a sound that plays, while another thread turns its knobs (decision
// 0254 items 7, 8, 12 and 13):
//
//   running<night> effect({.rate = 48000, .channels = 2});
//   effect.process(block);                    // the audio thread
//   effect.turn({.knobs = {.hold = 18}});     // any other thread, meanwhile
//
// There is always sound. What the effect cannot take, 16 channels for example, passes
// through as it came, and `refused` says why in a sentence.
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <expected>
#include <optional>
#include <span>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vtr/audio/chain.hpp>
#include <vtr/audio_effect/detail/id.hpp>
#include <vtr/audio_effect/detail/newest.hpp>
#include <vtr/audio_effect/knobs.hpp>

namespace vtr::audio_effect {
namespace detail {
struct of_form {
  audio::form like;
  [[nodiscard]] audio::form form() const noexcept { return like; }
};
// `needed` is what an earlier chain learned, for a part whose way to leave room takes it.
template <class Effect>
auto start(audio::form like, const Effect& how, std::optional<audio::decibels> needed = {}) {
  const auto told = [&](auto part) {
    if constexpr (requires { part.way.needed = needed; })
      part.way.needed = needed;
    return part;
  };
  return std::apply(
      [&](auto... each) { return audio::chain_for(of_form{like}, told(std::move(each))...); },
      how.effects());
}
// What runs for `audio::with_room`, which knows its room of now (vtr/audio/room.hpp). By its
// calls, so that an effect without one does not include that header.
template <class Part>
concept leaves_room = requires(const Part& part) {
  part.now().left.value;
  part.now().less.value;
  part.needed().has_value();
};
// The place of the first such part, or how many parts there are.
template <class Chain, std::size_t... Place>
constexpr std::size_t room_place(std::index_sequence<Place...>) {
  std::size_t first = sizeof...(Place);
  ((first = first == sizeof...(Place) &&
                    leaves_room<std::remove_cvref_t<
                        decltype(std::declval<const Chain&>().template running<Place>())>>
                ? Place
                : first),
   ...);
  return first;
}
// The numbers of now, from the audio thread to any other. Each is whole; they may be of two
// blocks that follow each other.
struct told_room {
  std::atomic<float> left{0}, less{0}, needed{-1}; // `needed` below 0 is not known
  static_assert(std::atomic<float>::is_always_lock_free);
};
struct no_room {};
template <class T>
inline constexpr bool is_tuple = false;
template <class... Parts>
inline constexpr bool is_tuple<std::tuple<Parts...>> = true;

// Whether a turn of a knob reaches this part of the chain: a description is set anew, and a
// function without anything inside has nothing that a knob could change.
template <class Part>
inline constexpr bool can_turn = audio::described<Part> || std::is_empty_v<Part>;
template <class Parts>
inline constexpr bool all_turn = false;
template <class... Parts>
inline constexpr bool all_turn<std::tuple<Parts...>> = (can_turn<Parts> && ...);

template <class Effect>
constexpr bool good_stops() {
  const Effect first{};
  return std::ranges::all_of(knobs_of<Effect>(), [&](const knob<Effect>& each) {
    return each.least < each.most && each.get(first) >= each.least && each.get(first) <= each.most;
  });
}
template <class Effect>
constexpr bool good_names() {
  const auto all = knobs_of<Effect>();
  for (std::size_t i = 0; i < all.size(); ++i)
    for (std::size_t j = 0; j <= i; ++j)
      if (all[i].name.empty() || (i != j && all[i].name == all[j].name))
        return false;
  return true;
}
} // namespace detail

// The room that an effect leaves for itself just now, when one of its parts is an
// `audio::with_room`: for a display, and `needed` for the program to keep.
struct room_now {
  audio::decibels left{0};                 // how far all of the sound is turned down
  audio::decibels less{0};                 // by how much the effect is weaker than it was set
  std::optional<audio::decibels> needed{}; // the most of the last hour of sound, once it is known
};

// One thread plays (`process`), one at a time turns (`turn`), and the object is made and
// destroyed while neither does. All memory of the audio thread is inside the object.
template <class Effect>
class running {
  using parts = std::remove_cvref_t<decltype(std::declval<const Effect&>().effects())>;
  static_assert(detail::is_tuple<parts>,
                "effects() returns the parts of the chain as std::tuple{...}, also a single one");
  static_assert(!detail::has_knobs<Effect> || detail::all_turn<parts>,
                "an effect of your own beside knobs must be a description (vtr/audio/chain.hpp, "
                "`described`): a function or an object that was given a number keeps it, and the "
                "knob would turn without being heard");
  static_assert(detail::id_of<Effect>().size() == 16); // says itself what is wrong
  static_assert(detail::good_stops<Effect>(),
                "a knob's first stop is below its second, and its field starts between them");
  static_assert(detail::good_names<Effect>(), "each knob has a name of its own");

public:
  // A sample beyond this, 36 dB above full scale, is no sound but memory that a program played
  // by mistake. The effect gets silence for it: a filter would ring from 1e30 for seconds. All
  // up to it goes in as it is. An effect that cannot take the sound leaves it as it came.
  static constexpr float loudest = 64;

  // For a sound of this form, with the knobs where they stand. It begins with them: nobody
  // hears a knob or the strength move. `needed` is `room()->needed` of an earlier one, for a
  // part that leaves room by what it has learned. Throws: what `effects()` throws.
  explicit running(audio::form like, const positions<Effect>& first = {},
                   std::optional<audio::decibels> needed = {})
      : form_(like), chain_(detail::start(like, first.within_stops().knobs, needed)),
        newest_(wanted_of(first)), turned_(first.within_stops().knobs) {
    if (!chain_)
      return;
    tell_room();
    quiet_ = chain_->delay();
    const double strength = wanted_of(first).strength;
    if (strength == 1)
      return;
    // The chain glides to a strength in 20 ms: a little more than that, of silence.
    chain_->set_strength(strength);
    std::array<float, 8 * 64> silence{};
    for (double left = like.rate / 40 + 1; left > 0; left -= 64)
      chain_->process(std::span(silence).first(64 * like.channels));
  }
  running(const running&) = delete;
  running& operator=(const running&) = delete;

  // Why the sound passes through as it came, or null when the effect works.
  [[nodiscard]] const audio::refusal* refused() const noexcept {
    return chain_ ? nullptr : &chain_.error();
  }
  // By how many frames the sound comes out later: the same for as long as the object lives,
  // whatever the knobs and the strength.
  [[nodiscard]] std::size_t delay() const noexcept { return chain_ ? chain_->delay() : 0; }

  // The audio thread: changes whole frames in place. `silent` says that nothing plays, and
  // that what is in `block` does not count. Returns whether the block is silent now: after
  // the last sound it takes a while, since an effect has an echo or a tail. Allocates
  // nothing, waits for nothing.
  bool process(std::span<float> block, bool silent = false) noexcept {
    if (silent)
      std::ranges::fill(block, 0.0F);
    if (!chain_)
      return silent;
    if (const wanted* to = newest_.take())
      apply(*to, std::make_index_sequence<std::tuple_size_v<parts>>());
    // Also what is no number.
    for (float& sample : block)
      sample = sample >= -loudest && sample <= loudest ? sample : 0.0F;
    chain_->process(block);
    tell_room();
    if (!silent) {
      quiet_ = 0;
      return false;
    }
    // Sound may still be inside a delay when a whole block comes out as zeros.
    quiet_ = std::min(quiet_ + block.size() / form_.channels, delay());
    return quiet_ == delay() && std::ranges::all_of(block, [](float x) { return x == 0; });
  }

  // Any other thread: from the next block on, without a click. Beyond its stop a knob stands
  // at the stop. Returns why the effect cannot have this, and then nothing has changed. Allocates
  // when a knob moves; the strength, on and off need no memory but what `effects()` takes.
  // Throws: `std::bad_alloc` and what `effects()` throws; nothing has changed then.
  std::optional<audio::refusal> turn(const positions<Effect>& to) {
    if (!chain_)
      return chain_.error();
    const Effect knobs = to.within_stops().knobs;
    if (!same_knobs(knobs, turned_)) {
      // Asked of a chain of its own, on the heap: the audio thread has nobody to tell.
      const auto* trial = new started(detail::start(form_, knobs));
      const std::optional<audio::refusal> no =
          *trial ? std::nullopt : std::optional(trial->error());
      delete trial;
      if (no)
        return no;
    }
    newest_.put(wanted_of(to));
    turned_ = knobs;
    return std::nullopt;
  }

  // Any thread: the room after the last block. Nothing for an effect without `with_room`, and for
  // one that is refused. With several, the first one's.
  [[nodiscard]] std::optional<room_now> room() const noexcept {
    if constexpr (has_room) {
      if (!chain_)
        return std::nullopt;
      const auto read = [](const std::atomic<float>& from) {
        return audio::decibels(static_cast<double>(from.load(std::memory_order_relaxed)));
      };
      room_now is{.left = read(told_.left), .less = read(told_.less)};
      if (const auto needed = read(told_.needed); needed.value >= 0)
        is.needed = needed;
      return is;
    } else {
      return std::nullopt;
    }
  }

private:
  using started = decltype(detail::start(audio::form{}, std::declval<const Effect&>()));
  static constexpr std::size_t room_place = detail::room_place<typename started::value_type>(
      std::make_index_sequence<std::tuple_size_v<parts>>());
  static constexpr bool has_room = room_place < std::tuple_size_v<parts>;
  // The audio thread, or the constructor.
  void tell_room() noexcept {
    if constexpr (has_room) {
      const auto now = chain_->template running<room_place>().now();
      const auto tell = [](std::atomic<float>& to, double value) {
        to.store(static_cast<float>(value), std::memory_order_relaxed);
      };
      tell(told_.left, now.left.value);
      tell(told_.less, now.less.value);
      tell(told_.needed, now.needed ? now.needed->value : -1);
    }
  }
  // What the audio thread is told: the descriptions, and nothing for the other parts.
  template <class Part>
  using kept = std::conditional_t<audio::described<Part>, Part, std::monostate>;
  template <class Parts>
  struct keep;
  template <class... Parts>
  struct keep<std::tuple<Parts...>> {
    using type = std::tuple<kept<Parts>...>;
  };
  struct wanted {
    typename keep<parts>::type each;
    double strength;
  };

  template <class Part>
  static kept<Part> kept_of(const Part& part) {
    if constexpr (audio::described<Part>)
      return part;
    else
      return {};
  }
  static wanted wanted_of(const positions<Effect>& to) {
    const auto good = to.within_stops();
    return {std::apply([](const auto&... each) { return std::tuple(kept_of(each)...); },
                       good.knobs.effects()),
            good.on ? good.strength : 0};
  }
  template <std::size_t... Place>
  void apply(const wanted& to, std::index_sequence<Place...>) noexcept {
    const auto one = [&]<std::size_t At>() {
      // `turn` has tried it: this cannot fail.
      if constexpr (audio::described<std::tuple_element_t<At, parts>>)
        (void)chain_->template set<At>(std::get<At>(to.each));
    };
    (one.template operator()<Place>(), ...);
    chain_->set_strength(to.strength);
  }

  static bool same_knobs(const Effect& a, const Effect& b) {
    return std::ranges::all_of(detail::knobs_of<Effect>(), [&](const knob<Effect>& each) {
      return each.get(a) == each.get(b);
    });
  }

  audio::form form_;
  started chain_; // or why there is none
  detail::newest<wanted> newest_;
  Effect turned_;         // where `turn` left the knobs, which the chain can have
  std::size_t quiet_ = 0; // silent frames since the last sound, up to the delay
  [[no_unique_address]] std::conditional_t<has_room, detail::told_room, detail::no_room> told_;
};
} // namespace vtr::audio_effect
