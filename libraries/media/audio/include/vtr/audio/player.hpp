// Sounds in memory that play, and go over into one another (decision 0247 item 17):
//
//   player garden(stereo(48000));
//   garden.play(rain, {.again = true});   // now, and over and over
//   garden.fade_to(birds, 2s);            // the rain goes while the birds come
//   garden.stop(3s);                      // whatever is heard goes
//   garden.fill(block);                   // in the audio callback: the next samples
//
// All calls are for the audio thread: none allocates, takes a lock or throws, and each does a
// bounded amount of work. A player belongs to one thread at a time.
//
// The player reads the program's sounds and copies none. A sound stays where it is, unchanged,
// until it is no longer heard: until `playing()` is false, or the player is gone. A temporary
// sound does not compile.
//
// The same calls at the same frames give the same samples, whatever blocks are asked for.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <numbers>
#include <span>
#include <vtr/audio/chain.hpp>
#include <vtr/audio/error.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/fmath/fmath.hpp>

namespace vtr::audio {
// How a sound is played: `again` starts it from the front whenever it has ended. Nothing is
// faded there, so a loop is as smooth as its recording.
struct playback {
  bool again = false;
};

// Plays sounds of one sample rate for `Room` loudspeakers at most. A mono sound goes to every
// loudspeaker; any other needs as many channels as the player has.
template <unsigned Room>
class player {
  static_assert(Room > 0, "a player needs room for a channel");

public:
  // The shortest and the longest fade; a time outside is taken for the nearer one.
  static constexpr double shortest_fade_seconds = 0.01, longest_fade_seconds = 3600;

  // Throws: `invalid_argument` with an `audio::error` for a rate or a number of channels that
  // cannot be.
  explicit player(layout<Room> like) : form_{like.rate, like.channels} {
    if (!(like.rate >= 1 && like.rate <= detail::most_rate))
      raise<invalid_argument>(error::rate);
    if (like.channels == 0 || like.channels > Room)
      raise<invalid_argument>(error::channels);
  }

  // Plays `sound` from the next frame on, at once and at its full level. What was heard goes
  // in 10 ms. A sound that does not begin near silence (-40 dB) comes in 10 ms, since it would
  // click. An empty one has ended at once.
  //
  // Errors, and nothing changes: `other_rate`, `other_channels`, `partial_frame`.
  template <whole_sound Sound>
  [[nodiscard]] std::expected<void, error> play(const Sound& sound, playback how = {}) noexcept {
    const auto made = voice_for(sound, how);
    if (!made)
      return std::unexpected(made.error());
    waits_ = false;
    fade_out(shortest_fade_seconds);
    if (made->frames > 0)
      ask({.next = *made, .fades = !made->begins_softly(form_.channels)});
    return {};
  }
  template <whole_sound Sound>
  std::expected<void, error> play(const Sound&&, playback = {}) = delete; // it would be gone

  // What is heard goes in `time` while `sound` comes, as loud together as each alone when the
  // two have nothing to do with each other (equal power). Where nothing is heard, the sound
  // comes out of silence. During another fade, all that is heard goes on from the level that it
  // has, so nothing jumps.
  //
  // Four sounds can be heard at once. With four, the new one waits until the first has gone,
  // and of several that wait the last one wins. Errors as for `play`.
  template <whole_sound Sound>
  [[nodiscard]] std::expected<void, error> fade_to(const Sound& sound, duration time,
                                                   playback how = {}) noexcept {
    const auto made = voice_for(sound, how);
    if (!made)
      return std::unexpected(made.error());
    waits_ = false;
    if (made->frames == 0)
      fade_out(time.seconds);
    else
      ask({.next = *made, .fades = true, .seconds = time.seconds});
    return {};
  }
  template <whole_sound Sound>
  std::expected<void, error> fade_to(const Sound&&, duration, playback = {}) = delete;

  // Everything that is heard goes in `time`, and what waits is forgotten.
  void stop(duration time = duration(shortest_fade_seconds)) noexcept {
    waits_ = false;
    fade_out(time.seconds);
  }

  // Fills a block with the next samples, all of it: silence where nothing plays. Returns how
  // many samples were no numbers, and are silence, or beyond `float`. A block that ends inside
  // a frame is a mistake of the program, and panics.
  std::size_t fill(std::span<float> block) noexcept {
    VTR_ASSERT(block.size() % form_.channels == 0);
    std::size_t replaced = 0;
    for (; !block.empty(); block = block.subspan(form_.channels)) {
      std::array<double, Room> sum{};
      const auto frame = std::span(sum).first(form_.channels);
      for (voice& one : voices_)
        if (one.frames > 0)
          one.add_to(frame, replaced);
      for (unsigned channel = 0; channel < form_.channels; ++channel)
        block[channel] = static_cast<float>(detail::finite(frame[channel], replaced));
      if (waits_)
        begin_waiting();
    }
    return replaced;
  }

  // Whether anything is still to be heard, or waits for its turn.
  [[nodiscard]] bool playing() const noexcept {
    return waits_ || std::ranges::any_of(voices_, [](const voice& one) { return one.frames > 0; });
  }
  [[nodiscard]] audio::form form() const noexcept { return form_; }

private:
  // A place in a sound of the program's, and how loud it is there. `frames` of 0 is no voice.
  struct voice {
    const float* samples = nullptr; // the program's, `frames * channels` of them
    std::size_t frames = 0, at = 0; // `at` is the next one to be heard
    unsigned channels = 1;
    bool again = false, goes = false;   // `goes`: the fade ends in silence, and so does the voice
    double level = 1;                   // now
    double from = 1;                    // where the fade began, for one that goes
    std::uint64_t left = 0, length = 1; // frames of the fade; `left` of 0 is no fade

    [[nodiscard]] double sample(std::size_t frame, unsigned channel,
                                std::size_t& replaced) const noexcept {
      return detail::finite(
          static_cast<double>(samples[frame * channels + (channels == 1 ? 0 : channel)]), replaced);
    }
    [[nodiscard]] bool begins_softly(unsigned speakers) const noexcept {
      std::size_t replaced = 0;
      for (unsigned channel = 0; channel < speakers; ++channel)
        if (fmath::fabs(sample(0, channel, replaced)) > 0.01)
          return false;
      return true;
    }
    void come(std::uint64_t in) noexcept {
      level = 0;
      left = length = in;
      goes = false;
    }
    void go(std::uint64_t in) noexcept {
      from = level;
      left = length = in;
      goes = true;
    }
    // Adds the next frame, and is no voice any more after its last one.
    void add_to(std::span<double> frame, std::size_t& replaced) noexcept {
      if (left > 0) {
        --left;
        const double part = static_cast<double>(left) / static_cast<double>(length);
        // A quarter of a circle: the squares of the two levels add up to 1.
        const double quarter = fmath::sin(part * std::numbers::pi / 2);
        if (goes)
          level = from * quarter;
        else
          level = left == 0 ? 1 : fmath::cos(part * std::numbers::pi / 2);
        if (goes && left == 0) {
          frames = 0;
          return;
        }
      }
      for (unsigned channel = 0; channel < frame.size(); ++channel)
        frame[channel] += level * sample(at, channel, replaced);
      if (++at < frames)
        return;
      at = 0;
      if (!again)
        frames = 0;
    }
  };
  // What was asked for: a sound, and whether it comes slowly.
  struct wish {
    voice next{};
    bool fades = false;
    double seconds = shortest_fade_seconds;
  };

  template <whole_sound Sound>
  std::expected<voice, error> voice_for(const Sound& sound, playback how) const noexcept {
    const std::span<const float> samples(sound.samples);
    const audio::form like = sound.form();
    if (like.rate != form_.rate)
      return std::unexpected(error::other_rate);
    if (like.channels != 1 && like.channels != form_.channels)
      return std::unexpected(error::other_channels);
    if (samples.size() % like.channels != 0)
      return std::unexpected(error::partial_frame);
    return voice{.samples = samples.data(),
                 .frames = samples.size() / like.channels,
                 .channels = like.channels,
                 .again = how.again};
  }
  [[nodiscard]] std::uint64_t frames_of(double seconds) const noexcept {
    const double bounded = // a time that is no number is the shortest
        seconds > shortest_fade_seconds ? std::min(seconds, longest_fade_seconds)
                                        : shortest_fade_seconds;
    return static_cast<std::uint64_t>(std::max(1.0, bounded * form_.rate));
  }
  void fade_out(double seconds) noexcept {
    for (voice& one : voices_)
      if (one.frames > 0)
        one.go(frames_of(seconds));
  }
  void ask(const wish& asked) noexcept {
    asked_ = asked;
    waits_ = true;
    begin_waiting();
  }
  // Begins what waits if a voice is free for it.
  void begin_waiting() noexcept {
    const auto free =
        std::ranges::find_if(voices_, [](const voice& one) { return one.frames == 0; });
    if (free == voices_.end())
      return;
    waits_ = false;
    if (asked_.fades)
      fade_out(asked_.seconds);
    *free = asked_.next;
    if (asked_.fades)
      free->come(frames_of(asked_.seconds));
  }

  audio::form form_;
  std::array<voice, 4> voices_{};
  wish asked_{};
  bool waits_ = false; // `asked_` is to begin as soon as a voice is free
};
} // namespace vtr::audio
