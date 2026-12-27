// Effects one after the other, for a sound that plays or a whole recording (decision 0247
// item 13):
//
//   chain voice{stereo(48000), high_pass(80_Hz), gain(6_dB)};  // for the audio callback
//   voice.process(block);                                      // in place
//   apply(recording, high_pass(80_Hz), gain(6_dB));            // a sound in memory
//   auto clean = chain_for(file, notch(50_Hz));                // a form that a file has
//
// All memory is inside the chain, and `sizeof` tells how much. `process`, `set` and
// `set_strength` are for the audio thread: they allocate nothing, take no lock, throw
// nothing and do a bounded amount of work. A chain belongs to one thread at a time.
//
// The same sound gives the same samples whatever blocks it comes in. What comes out is
// always finite: a sample that is no number is silence, one beyond `float` the largest
// there is, and `process` counts both.
//
// An effect may be the program's own, `noexcept` in both forms:
//  - a function from a sample to a sample, called for each one, all channels alike;
//  - an object with `process(std::span<double> frames)`, which gets whole frames, the
//    channels side by side, 1 to 64 at a time. If it has `start(double rate, unsigned
//    channels)`, that is called once, when the chain is made.
// It lives in the chain. What it gives is made finite before the next effect.
#pragma once
#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <optional>
#include <span>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/audio/detail/running.hpp>
#include <vtr/audio/detail/words.hpp>
#include <vtr/audio/effects.hpp>
#include <vtr/audio/error.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::audio {
// Something that says how it is laid out: a `sound`, or a file that is open.
template <class T>
concept has_form = requires(const T& source) {
  { source.form() } -> std::convertible_to<form>;
};

// A whole sound in memory: an `audio_sample::sound`, or what has its `form()` and `samples`.
template <class T>
concept whole_sound =
    has_form<T> && requires(const T& sound) { std::span<const float>(sound.samples); };

// An effect that is a description, as those of effects.hpp and band.hpp, or of another
// library: a few numbers that can be compared, with a `name()` for the text of a refusal, and
// `at` if it has a pitch. The chain keeps its `running<Room>`, whose calls are `noexcept`:
//
//   std::expected<void, error> start(const T& how, double rate, unsigned channels)
//       once, before the rest, with 1 to 10^7 frames a second and 1 to `Room` channels
//   std::expected<void, error> change(const T& how)
//       from the next frame, without a click; on an error the old one goes on
//   void process(std::span<double> frames)
//       1 to 64 whole frames, finite, changed in place to finite ones; or `process(frames,
//       std::span<const double> beside)`, with the loudest sample of another sound in each
//   void settle()
//       after every 64th frame of the sound: what is nearly nothing becomes 0
//   static constexpr std::size_t most_delay; std::size_t delay()
//       only if what comes out is later than what went in: by how many frames
template <class T>
concept described = requires(const T& how) {
  typename T::template running<1>;
  how.name();
};

namespace detail {
inline constexpr std::size_t piece_frames = 64;
inline constexpr double most_sample = std::numeric_limits<float>::max();

template <class Effect>
concept takes_frames =
    requires(Effect& effect, std::span<double> frames) { effect.process(frames); };

// `sample` as something an effect can take. `replaced` counts what had to be changed.
inline double finite(double sample, std::size_t& replaced) noexcept {
  if (fmath::fabs(sample) <= most_sample)
    return sample;
  ++replaced;
  return !fmath::isfinite(sample) ? 0 : sample < 0 ? -most_sample : most_sample;
}

// The program's own effect, with the calls of detail/running.hpp.
template <class Effect>
class running_own {
public:
  explicit running_own(Effect effect) : effect_(std::move(effect)) {
    if constexpr (takes_frames<Effect>)
      static_assert(noexcept(effect_.process(std::span<double>())),
                    "the effect's process() must be noexcept: the audio thread calls it, and "
                    "nobody there could catch what it throws");
    else {
      static_assert(std::is_invocable_r_v<double, Effect&, double>,
                    "an effect is one of vtr::audio's, a function from double to double, or an "
                    "object with process(std::span<double> frames)");
      static_assert(std::is_nothrow_invocable_v<Effect&, double>,
                    "the effect's function must be noexcept: the audio thread calls it, and "
                    "nobody there could catch what it throws");
    }
  }
  void start(double rate, unsigned channels) noexcept {
    if constexpr (requires { effect_.start(rate, channels); }) {
      static_assert(noexcept(effect_.start(rate, channels)),
                    "the effect's start() must be noexcept, as its process() is");
      effect_.start(rate, channels);
    }
  }
  std::size_t process(std::span<double> frames) noexcept {
    if constexpr (takes_frames<Effect>)
      effect_.process(frames);
    std::size_t replaced = 0;
    for (double& sample : frames) {
      if constexpr (!takes_frames<Effect>)
        sample = effect_(sample);
      sample = finite(sample, replaced);
    }
    return replaced;
  }
  void settle() noexcept {}

private:
  Effect effect_;
};

template <class Effect, unsigned Room>
struct running_of {
  using type = running_own<Effect>;
};
template <described Effect, unsigned Room>
struct running_of<Effect, Room> {
  using type = typename Effect::template running<Room>;
};
template <class Effect, unsigned Room>
using running = typename running_of<Effect, Room>::type;
// What runs and is given another sound too.
template <class Running>
concept listening = requires(Running& runs, std::span<double> frames,
                             std::span<const double> beside) { runs.process(frames, beside); };

// The program's own effect moves into what runs; of a description nothing is needed yet.
template <class Effect, unsigned Room>
running<Effect, Room> made(Effect& effect) {
  if constexpr (described<Effect>)
    return {};
  else
    return running<Effect, Room>(std::move(effect));
}
struct unstarted {}; // a chain that `chain_for` has yet to start

template <class Running>
inline constexpr std::size_t most_delay = 0; // frames
template <class Running>
  requires requires { Running::most_delay; }
inline constexpr std::size_t most_delay<Running> = Running::most_delay;

// The last samples that came, for a mixture with what comes out later.
template <std::size_t Samples>
class dry_sound {
public:
  // Takes a sample and returns the one that came `late` before; `late` is always the same.
  float swap(float sample, std::size_t late) noexcept {
    const float before = std::exchange(samples_[at_], sample);
    at_ = at_ + 1 == late ? 0 : at_ + 1;
    return before;
  }

private:
  std::array<float, Samples> samples_{};
  std::size_t at_ = 0; // the oldest
};
template <>
class dry_sound<0> {};

template <class Effect, class... Effects>
consteval std::size_t place_of() {
  std::size_t place = 0, at = 0;
  ((std::same_as<Effect, Effects> ? place = at++ : at++), ...);
  return place;
}

// Of an effect that lets something go over full scale at times, and of one that takes it off.
template <class Effect>
concept goes_over = requires { requires Effect::goes_over; };
template <class Effect>
concept holds_peaks = requires { requires Effect::holds_peaks; };
template <class... Effects>
consteval void check_peaks() {
  constexpr bool held = [] {
    bool over = false;
    ((over = (over && !holds_peaks<Effects>) || goes_over<Effects>), ...);
    return !over;
  }();
  static_assert(held, "this way to leave room lets a loud beat go over full scale for a while: "
                      "put a limiter{} behind it in the chain, or say limited_behind{} as the "
                      "third of with_room where something else limits");
}
} // namespace detail

// What `apply` did.
struct applied {
  std::uint64_t replaced; // samples that were no numbers, or beyond `float`
};

// The effects that a sound goes through, one after the other, with room for `Room` channels.
// Everything they need is inside the object.
template <unsigned Room, class... Effects>
class chain {
  static_assert(Room > 0, "a chain needs room for a channel");
  static_assert(sizeof...(Effects) <= detail::most_effects, "at most 32 effects in one chain");
  template <class Effect>
  static constexpr std::size_t times = (std::size_t{std::same_as<Effect, Effects>} + ... + 0);
  static constexpr bool listens = (detail::listening<detail::running<Effects, Room>> || ...);
  static constexpr std::size_t most_delay =
      (detail::most_delay<detail::running<Effects, Room>> + ... + 0);

public:
  // A chain for a form that the program wrote: `mono(48000)`, `stereo(48000)` or a
  // `layout<8>{rate, 6}`. For the form of a file or a sound, take `chain_for`.
  // Throws: `invalid_argument` with an `audio::error` for a rate, a number of channels or
  // an effect that cannot be, and what moving the program's own effects throws.
  explicit chain(layout<Room> like, Effects... effects) : chain(detail::unstarted{}, effects...) {
    detail::check_peaks<Effects...>();
    if (const auto no = start({like.rate, like.channels}, effects...))
      raise<invalid_argument>(no->why);
  }
  // For `chain_for` only.
  explicit chain(detail::unstarted, Effects&... effects)
      : running_(detail::made<Effects, Room>(effects)...) {}

  // Changes a block in place and returns how many samples were no numbers, or beyond
  // `float`. `block` is whole frames, the channels side by side: anything else is a mistake
  // of the program, and panics. An empty one does nothing.
  std::size_t process(std::span<float> block) noexcept {
    static_assert(!listens, "an effect of this chain listens to another sound: give it that "
                            "sound too, as process(block, voice)");
    return process_all(block, {});
  }
  // The same for a chain with an effect that listens to another sound, as `duck` does.
  // `beside` is that sound for the same frames, mono or with as many channels as the chain has,
  // and stays as it is. Its samples that are no numbers are silence, and count too.
  std::size_t process(std::span<float> block, std::span<const float> beside) noexcept {
    static_assert(listens, "no effect of this chain listens to another sound");
    VTR_ASSERT(beside.size() == block.size() || beside.size() == block.size() / channels_);
    return process_all(block, beside);
  }

  // Changes a setting while the sound goes on, without a click: `set(high_pass(100_Hz))`
  // for the only effect of this type, `set<1>(...)` for the one at a place, the first being
  // 0. Setting what is set already is one comparison.
  //
  // Gains and thresholds glide in 20 ms. A new filter runs unheard until it has settled,
  // for seven of its time constants (10 s at most), and is then faded to in 20 ms: a
  // high-pass at 100 Hz is heard after 36 ms, a notch at 50 Hz with a q of 10 after half a
  // second. What is set meanwhile waits, and the last one wins.
  //
  // Errors, and the old setting stays: `pitch`, `setting`.
  template <std::size_t Place>
    requires(Place < sizeof...(Effects))
  [[nodiscard]] std::expected<void, error>
  set(const std::tuple_element_t<Place, std::tuple<Effects...>>& how) noexcept {
    static_assert(described<std::remove_cvref_t<decltype(how)>>,
                  "the program's own effect is changed by the program: let it read an atomic");
    return std::get<Place>(running_).change(how);
  }
  template <described Effect>
    requires(times<Effect> == 1) // with two of a type, name the place: set<1>(...)
  [[nodiscard]] std::expected<void, error> set(const Effect& how) noexcept {
    return set<detail::place_of<Effect, Effects...>()>(how);
  }

  // How far an effect turns its part of the sound down at the end of the last block, 0 dB or
  // less, for a display: `sound.turned<held_band>()`. For effects whose `running` has
  // `turned()`; the place is named as for `set`.
  template <std::size_t Place>
    requires(Place < sizeof...(Effects))
  [[nodiscard]] decibels turned() const noexcept
    requires requires(
        const std::tuple_element_t<Place, std::tuple<detail::running<Effects, Room>...>>& runs) {
      runs.turned();
    }
  {
    return std::get<Place>(running_).turned();
  }
  template <described Effect>
    requires(times<Effect> == 1)
  [[nodiscard]] decibels turned() const noexcept {
    return turned<detail::place_of<Effect, Effects...>()>();
  }
  // What runs for an effect, for a display that reads more of it than `turned`: an effect whose
  // `running` has such calls names them in its own header. To be asked by the thread that calls
  // `process`. The place is named as for `set`.
  template <std::size_t Place>
    requires(Place < sizeof...(Effects))
  [[nodiscard]] const auto& running() const noexcept {
    return std::get<Place>(running_);
  }
  template <described Effect>
    requires(times<Effect> == 1)
  [[nodiscard]] const auto& running() const noexcept {
    return running<detail::place_of<Effect, Effects...>()>();
  }

  // How much of the effects is heard: 0 is the sound as it came, 1 as it goes out of the
  // last effect, and between them is the mixture. Glides there in 20 ms. What is outside
  // is taken for the nearer end; what is no number changes nothing.
  void set_strength(double strength) noexcept {
    if (strength == strength)
      strength_.aim(std::clamp(strength, 0.0, 1.0), glide_);
  }

  [[nodiscard]] audio::form form() const noexcept { return {rate_, channels_}; }
  // How many frames later the sound comes out than it goes in: 0 but for a chain with a
  // `limiter`, which has to hear what comes.
  [[nodiscard]] std::size_t delay() const noexcept {
    if constexpr (most_delay == 0)
      return 0;
    else
      return delay_;
  }

  // For `apply` only: a whole sound, from which the delay is taken out again.
  template <class Sound>
  std::expected<applied, refusal> whole(Sound& sound) {
    std::span<float> samples(sound.samples);
    if constexpr (most_delay == 0) {
      return applied{.replaced = process(samples)};
    } else {
      std::array<float, detail::piece_frames * Room> piece;
      const std::size_t late = delay_ * channels_, whole = samples.size() + late;
      std::size_t replaced = 0;
      for (std::size_t at = 0; at < whole; at += detail::piece_frames * channels_) {
        const auto part =
            std::span(piece).first(std::min(detail::piece_frames * channels_, whole - at));
        for (std::size_t i = 0; i < part.size(); ++i)
          part[i] = at + i < samples.size() ? samples[at + i] : 0;
        replaced += process(part);
        for (std::size_t i = at < late ? std::min(late - at, part.size()) : 0; i < part.size(); ++i)
          samples[at + i - late] = part[i];
      }
      return applied{.replaced = replaced};
    }
  }

private:
  template <has_form Source, class... Each>
    requires((!has_form<Each>) && ...)
  friend std::expected<chain<8, Each...>, refusal> chain_for(const Source&, Each...);
  template <unsigned, class...>
  friend class chain; // one with a change of the rate has two others inside

  // Makes ready what runs, or says what cannot.
  std::optional<refusal> start(audio::form like, const Effects&... effects) noexcept {
    if (!(like.rate >= 1 && like.rate <= detail::most_rate))
      return detail::refuse(error::rate, like, Room);
    if (like.channels == 0 || like.channels > Room)
      return detail::refuse(error::channels, like, Room);
    rate_ = like.rate;
    channels_ = like.channels;
    glide_ = detail::glide_frames(like.rate);
    std::optional<refusal> no;
    unsigned place = 0;
    const auto one = [&](auto& runs, const auto& how) {
      if constexpr (described<std::remove_cvref_t<decltype(how)>>) {
        if (const auto done = runs.start(how, rate_, channels_); !done)
          no = detail::refuse(done.error(), like, how, place);
      } else {
        runs.start(rate_, channels_);
      }
      if constexpr (detail::most_delay<std::remove_cvref_t<decltype(runs)>> > 0)
        delay_ += runs.delay();
      ++place;
      return !no;
    };
    std::apply([&](auto&... runs) { (void)(one(runs, effects) && ...); }, running_);
    return no;
  }

  // `beside` is empty where no effect listens to it.
  std::size_t process_all(std::span<float> block, std::span<const float> beside) noexcept {
    VTR_ASSERT(block.size() % channels_ == 0);
    const std::size_t others = beside.size() == block.size() ? channels_ : 1;
    std::size_t replaced = 0;
    while (!block.empty()) {
      const std::size_t room = (detail::piece_frames - settled_) * channels_;
      const auto piece = block.first(std::min(room, block.size()));
      block = block.subspan(piece.size());
      const std::size_t frames = piece.size() / channels_;
      if constexpr (listens) {
        replaced += process_piece(piece, beside.first(frames * others), others);
        beside = beside.subspan(frames * others);
      } else {
        replaced += process_piece(piece, {}, 0);
      }
      settled_ += static_cast<unsigned>(frames);
      if (settled_ == detail::piece_frames) {
        settled_ = 0;
        std::apply([](auto&... each) { (each.settle(), ...); }, running_);
      }
    }
    return replaced;
  }

  // At most 64 frames, and the sound beside them with `others` channels.
  std::size_t process_piece(std::span<float> piece, std::span<const float> beside,
                            std::size_t others) noexcept {
    std::array<double, detail::piece_frames * Room> memory; // NOLINT: written before it is read
    const auto frames = std::span(memory).first(piece.size());
    std::size_t replaced = 0, again = 0;
    for (std::size_t i = 0; i < piece.size(); ++i)
      frames[i] = detail::finite(static_cast<double>(piece[i]), replaced);
    std::array<double, listens ? detail::piece_frames : 0> loudest{}; // of each frame beside
    if constexpr (listens)
      for (std::size_t i = 0; i < beside.size(); ++i) {
        const double sample = detail::finite(static_cast<double>(beside[i]), replaced);
        loudest[i / others] = std::max(loudest[i / others], fmath::fabs(sample));
      }
    const auto one = [&](auto& runs) {
      if constexpr (detail::listening<std::remove_cvref_t<decltype(runs)>>)
        runs.process(frames, std::span<const double>(loudest).first(piece.size() / channels_));
      else if constexpr (std::is_void_v<decltype(runs.process(frames))>)
        runs.process(frames);
      else
        replaced += runs.process(frames);
    };
    std::apply([&](auto&... runs) { (one(runs), ...); }, running_);
    const bool whole = !strength_.moving() && strength_.now() == 1;
    double part = 1;
    for (std::size_t i = 0; i < piece.size(); ++i) {
      double sample = frames[i];
      if constexpr (most_delay > 0)
        piece[i] = dry_.swap(piece[i], delay_ * channels_);
      if (!whole) {
        if (i % channels_ == 0)
          part = strength_.next();
        const double before = detail::finite(static_cast<double>(piece[i]), again);
        sample = part == 1 ? sample : before + part * (sample - before);
      }
      piece[i] = static_cast<float>(detail::finite(sample, replaced));
    }
    return replaced;
  }

  std::tuple<detail::running<Effects, Room>...> running_;
  double rate_ = 1;
  detail::glide strength_{1};
  std::uint32_t glide_ = 1; // frames from one strength to the next
  unsigned channels_ = 1;
  unsigned settled_ = 0; // frames since the last 64th
  struct none {};
  [[no_unique_address]] std::conditional_t<most_delay == 0, none, std::size_t> delay_{}; // frames
  [[no_unique_address]] detail::dry_sound<most_delay * Room> dry_;
};
template <unsigned Room, class... Effects>
chain(layout<Room>, Effects...) -> chain<Room, Effects...>;

// A chain for a sound or a file, `source`, which may be anything: with room for 8 channels,
// or a refusal whose text says what cannot be and why. Throws only what copying the
// program's own effects throws.
template <has_form Source, class... Effects>
  requires((!has_form<Effects>) && ...)
[[nodiscard]] std::expected<chain<8, Effects...>, refusal> chain_for(const Source& source,
                                                                     Effects... effects) {
  detail::check_peaks<Effects...>();
  std::expected<chain<8, Effects...>, refusal> made(std::in_place, detail::unstarted{}, effects...);
  if (auto no = made->start(source.form(), effects...))
    return std::unexpected(*no);
  return made;
}

// Runs the effects over a whole sound in memory (an `audio_sample::sound`) and changes it. On a
// refusal the sound is as it was. The delay of an effect is taken out again. Only a `to_rate`
// (rate.hpp) allocates, for the new samples: `memory` where there is none. Not for the audio
// thread: it takes as long as the sound needs. Throws only what copying the program's own effects
// throws.
template <has_form Sound, class... Effects>
  requires requires(Sound& sound) { std::span<float>(sound.samples); }
[[nodiscard]] std::expected<applied, refusal> apply(Sound& sound, Effects... effects) {
  auto made = chain_for(std::as_const(sound), std::move(effects)...);
  if (!made)
    return std::unexpected(made.error());
  if (std::span<float>(sound.samples).size() % sound.channels != 0)
    return std::unexpected(detail::refuse(error::partial_frame, sound.form(), 8));
  return made->whole(sound);
}
} // namespace vtr::audio
