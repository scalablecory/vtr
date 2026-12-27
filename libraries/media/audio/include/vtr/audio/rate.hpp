// Another sample rate, as an effect (decision 0247 item 23):
//
//   apply(song, to_rate(48_kHz), limiter{});        // a sound in memory; its rate changes too
//
//   chain call{mono(8000), high_pass(300_Hz), to_rate(48_kHz)};    // a telephone, live
//   const auto [taken, given] = call.process(in, out);             // two blocks, not one
//
// The effects before it run at the old rate, and those behind it at the new one. The filter is
// that of the library signal-resample, whose README has its numbers: the same up to 0.458 of
// the lower rate (20 kHz between 44100 and 48000), and more than 130 dB of silence beside it.
// Two rates that are the same change no bit.
//
// A chain with it has two blocks, so it cannot also have an effect that listens to another
// sound, as `duck` does, nor a strength.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <new>
#include <optional>
#include <span>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/audio/chain.hpp>
#include <vtr/audio/detail/words.hpp>
#include <vtr/audio/error.hpp>
#include <vtr/signal_resample/resampler.hpp>

namespace vtr::audio {
// From 1 to 4000000 samples a second, and at most 256 times the old rate or a 256th of it.
struct to_rate {
  hertz rate;

  constexpr explicit to_rate(hertz wanted) noexcept : rate(wanted) {}
  friend constexpr bool operator==(const to_rate&, const to_rate&) = default;
  [[nodiscard]] static constexpr const char* name() noexcept { return "change of the rate"; }
  template <unsigned Room>
  using running = signal_resample::resampler<Room>; // for `chain` only
};

namespace detail {
// The chains of the effects before and behind the only `to_rate` of several.
template <unsigned Room, class Before, class... Effects>
struct around_rate;
template <unsigned Room, class... Before, class Next, class... Rest>
struct around_rate<Room, std::tuple<Before...>, Next, Rest...>
    : around_rate<Room, std::tuple<Before..., Next>, Rest...> {};
template <unsigned Room, class... Before, class... Rest>
struct around_rate<Room, std::tuple<Before...>, to_rate, Rest...> {
  static_assert(!(std::same_as<Rest, to_rate> || ...), "only one to_rate in a chain");
  using before = chain<Room, Before...>;
  using after = chain<Room, Rest...>;
  static constexpr std::size_t place = sizeof...(Before);
};
inline refusal refuse_rate(audio::form like, hertz to, unsigned place) noexcept {
  refusal made{.why = error::rate, .place = place};
  words(made.text) << "a sound with " << like.rate
                   << " samples a second cannot be made into one with " << to.value;
  return made;
}
template <class>
inline constexpr bool never = false;
} // namespace detail

// A chain with a `to_rate`. It is made as every other: from a form, or by `chain_for`.
template <unsigned Room, class... Effects>
  requires(std::same_as<Effects, to_rate> || ...)
class chain<Room, Effects...> {
  using around = detail::around_rate<Room, std::tuple<>, Effects...>;
  using before = typename around::before;
  using after = typename around::after;
  static_assert(!before::listens && !after::listens,
                "an effect that listens to another sound needs a chain without to_rate: the two "
                "sounds would not have the same number of frames");

public:
  // Throws: `invalid_argument` with an `audio::error`, as every chain does.
  explicit chain(layout<Room> like, Effects... effects) : chain(detail::unstarted{}, effects...) {
    detail::check_peaks<Effects...>();
    if (const auto no = start({like.rate, like.channels}, effects...))
      raise<invalid_argument>(no->why);
  }
  // For `chain_for` only.
  explicit chain(detail::unstarted none, Effects&... effects)
      : chain(none, std::tie(effects...), std::make_index_sequence<around::place>(),
              std::make_index_sequence<sizeof...(Effects) - around::place - 1>()) {}

  // Takes frames from `in` and puts frames into `out`, until one of the two is used up, and says
  // how many of each: `taken` and `given`. Both are whole frames; anything else panics. The
  // first frame that comes after an `end` begins a new sound.
  signal_resample::progress process(std::span<const float> in, std::span<float> out) noexcept {
    VTR_ASSERT(in.size() % channels() == 0 && out.size() % channels() == 0);
    if (ends_ != ending::not_yet) {
      if (in.empty())
        return {};
      begin();
    }
    return run(in, out);
  }
  // The sound has ended: puts what is left of it into `out`, says how many frames that were, and
  // is to be called until it says 0. Without room it does nothing, so a callback can call it
  // after each `process`, for the rest of its block.
  std::size_t end(std::span<float> out) noexcept {
    VTR_ASSERT(out.size() % channels() == 0);
    if (out.empty())
      return 0;
    if (ends_ == ending::not_yet) {
      ends_ = ending::before;
      left_ = before_.delay();
    }
    constexpr std::array<float, detail::piece_frames * Room> silence{};
    std::size_t given = 0;
    while (ends_ == ending::before && !out.empty()) { // what waits before the change of the rate
      const auto step =
          run(std::span(silence).first(std::min(left_, detail::piece_frames) * channels()), out);
      left_ -= step.taken;
      given += step.given;
      out = out.subspan(step.given * channels());
      if (left_ == 0 && step.taken == 0 && step.given == 0)
        ends_ = ending::rate;
    }
    piece memory; // NOLINT: written before it is read
    while (ends_ == ending::rate && !out.empty()) {
      const auto room = room_for(memory, out);
      const std::size_t frames = to_.end(room);
      given += give(room.first(frames * channels()), out);
      if (frames == 0) {
        ends_ = ending::after;
        left_ = after_.delay();
      }
    }
    while (ends_ == ending::after && left_ > 0 && !out.empty()) { // and what waits behind it
      const auto room =
          room_for(memory, out)
              .first(std::min(left_, room_for(memory, out).size() / channels()) * channels());
      std::ranges::fill(room, 0.0F);
      left_ -= room.size() / channels();
      given += give(room, out);
    }
    if (given == 0)
      begin();
    return given;
  }

  // Exactly how many frames of the old rate the next `frames` need, up to the end of the sound.
  [[nodiscard]] std::uint64_t needed(std::uint64_t frames) const noexcept {
    return frames == 0 ? 0 : drop_before_ + to_.needed(frames + drop_after_);
  }
  // How many frames a whole sound of `frames` becomes.
  [[nodiscard]] std::uint64_t length(std::uint64_t frames) const noexcept {
    return to_.length(frames);
  }
  // How far the chain hears ahead: a frame can come out when what follows it for so long is in.
  // Nothing is shifted: the first frame out is at the time of the first one in.
  [[nodiscard]] double window_seconds() const noexcept {
    return to_.window_seconds() + static_cast<double>(before_.delay()) / before_.form().rate +
           static_cast<double>(after_.delay()) / after_.form().rate;
  }
  // Samples so far that were no numbers, or beyond `float`.
  [[nodiscard]] std::uint64_t replaced() const noexcept { return replaced_ + to_.replaced(); }

  // As in every chain. The new rate cannot be changed.
  template <std::size_t Place>
    requires(Place < sizeof...(Effects))
  [[nodiscard]] std::expected<void, error>
  set(const std::tuple_element_t<Place, std::tuple<Effects...>>& how) noexcept {
    static_assert(Place != around::place, "a chain keeps its rate: make another chain");
    if constexpr (Place < around::place)
      return before_.template set<Place>(how);
    else
      return after_.template set<Place - around::place - 1>(how);
  }
  template <described Effect>
    requires((std::size_t{std::same_as<Effect, Effects>} + ...) == 1)
  [[nodiscard]] std::expected<void, error> set(const Effect& how) noexcept {
    return set<detail::place_of<Effect, Effects...>()>(how);
  }

  // The form that goes in, and the one that comes out.
  [[nodiscard]] audio::form form() const noexcept { return before_.form(); }
  [[nodiscard]] audio::form form_after() const noexcept { return after_.form(); }

  template <class Block>
  void process(Block&&) noexcept {
    static_assert(detail::never<Block>, "this chain changes the sample rate, so what comes out "
                                        "has another size: give it two blocks, process(in, out)");
  }
  template <class Strength>
  void set_strength(Strength) noexcept {
    static_assert(detail::never<Strength>, "this chain changes the sample rate: its sound cannot "
                                           "be mixed with the one that came");
  }

  // For `apply` only.
  template <class Sound>
  std::expected<applied, refusal> whole(Sound& sound) {
    static_assert(
        requires {
          sound.samples.resize(1);
          sound.rate = 1.0;
        }, "to_rate changes how many samples there are: the sound needs a std::vector of "
           "them, and a rate");
    const std::span<const float> in(sound.samples);
    const std::uint64_t frames = length(in.size() / channels());
    auto made = std::remove_cvref_t<decltype(sound.samples)>();
    try {
      if (frames > made.max_size() / channels())
        return std::unexpected(detail::refuse(error::memory, form(), Room));
      made.resize(static_cast<std::size_t>(frames) * channels());
    } catch (const std::bad_alloc&) {
      return std::unexpected(detail::refuse(error::memory, form(), Room));
    }
    const auto done = process(in, made);
    for (auto rest = std::span<float>(made).subspan(done.given * channels()); !rest.empty();)
      rest = rest.subspan(end(rest) * channels());
    sound.samples = std::move(made);
    sound.rate = form_after().rate;
    return applied{.replaced = replaced()};
  }

private:
  template <has_form Source, class... Each>
    requires((!has_form<Each>) && ...)
  friend std::expected<chain<8, Each...>, refusal> chain_for(const Source&, Each...);

  using piece = std::array<float, detail::piece_frames * Room>;
  // What an `end` is at: the frames that wait in the first chain, in the change of the rate, in
  // the second chain.
  enum class ending : std::uint8_t { not_yet, before, rate, after };

  template <class All, std::size_t... Before, std::size_t... After>
  chain(detail::unstarted none, [[maybe_unused]] All all, std::index_sequence<Before...>,
        std::index_sequence<After...>)
      : before_(none, std::get<Before>(all)...),
        after_(none, std::get<around::place + 1 + After>(all)...) {}

  std::optional<refusal> start(audio::form like, const Effects&... effects) noexcept {
    return start(like, std::tie(effects...), std::make_index_sequence<around::place>(),
                 std::make_index_sequence<sizeof...(Effects) - around::place - 1>());
  }
  template <class All, std::size_t... Before, std::size_t... After>
  std::optional<refusal> start(audio::form like, All all, std::index_sequence<Before...>,
                               std::index_sequence<After...>) noexcept {
    if (auto no = before_.start(like, std::get<Before>(all)...))
      return no;
    const double to = std::get<around::place>(all).rate.value;
    if (signal_resample::refused(like.rate, to))
      return detail::refuse_rate(like, hertz(to), around::place);
    to_ = signal_resample::resampler<Room>(like.rate, to, like.channels);
    if (auto no = after_.start({to, like.channels}, std::get<around::place + 1 + After>(all)...)) {
      no->place += around::place + 1;
      return no;
    }
    begin();
    return std::nullopt;
  }

  // Before the first frame of a sound. What an effect waits with is dropped as it comes, so
  // that nothing is shifted: after an `end` that is silence, else the rest of the old sound.
  void begin() noexcept {
    ends_ = ending::not_yet;
    to_.reset();
    drop_before_ = before_.delay();
    drop_after_ = after_.delay();
  }

  signal_resample::progress run(std::span<const float> in, std::span<float> out) noexcept {
    signal_resample::progress done;
    piece heard, made; // NOLINT: written before they are read
    while (!out.empty()) {
      const auto room = room_for(made, out);
      const std::uint64_t need = drop_before_ + to_.needed(room.size() / channels());
      const auto frames = static_cast<std::size_t>(
          std::min<std::uint64_t>(need, std::min(in.size() / channels(), detail::piece_frames)));
      const auto part = std::span(heard).first(frames * channels());
      std::ranges::copy(in.first(part.size()), part.begin());
      in = in.subspan(part.size());
      replaced_ += before_.process(part);
      const std::size_t drop = std::min(drop_before_, frames);
      drop_before_ -= drop;
      const auto step = to_.process(part.subspan(drop * channels()), room);
      done.taken += frames;
      done.given += give(room.first(step.given * channels()), out);
      if (frames == 0 && step.given == 0)
        break;
    }
    return done;
  }
  // The room for the next piece of the new rate, which has no more frames than `out` takes.
  std::span<float> room_for(piece& memory, std::span<const float> out) const noexcept {
    return std::span(memory).first(
        std::min(drop_after_ * channels() + out.size(), detail::piece_frames * channels()));
  }
  // Runs the effects behind the change over `made`, moves the frames to the front of `out`, and
  // `out` behind them. Returns how many.
  std::size_t give(std::span<float> made, std::span<float>& out) noexcept {
    replaced_ += after_.process(made);
    const std::size_t drop = std::min(drop_after_, made.size() / channels());
    drop_after_ -= drop;
    made = made.subspan(drop * channels());
    std::ranges::copy(made, out.begin());
    out = out.subspan(made.size());
    return made.size() / channels();
  }
  [[nodiscard]] unsigned channels() const noexcept { return before_.form().channels; }

  before before_;
  signal_resample::resampler<Room> to_{1, 1};
  after after_;
  std::uint64_t replaced_ = 0; // by the two chains
  // Frames that are still to be dropped, so that the delay of an effect is not heard.
  std::size_t drop_before_ = 0, drop_after_ = 0;
  std::size_t left_ = 0; // while a chain ends: frames of silence that are still to go in
  ending ends_ = ending::not_yet;
};
} // namespace vtr::audio
