// The gain in front of Contour (decision 0254 item 10): as `audio::gain`, but while a knob is
// turned the sound does not get over full scale either.
//
//   audio::chain sound{stereo(48000), turned_down{contour::room(how)}, how};
//
// A gain that glides as fast as the filters behind it is too loud for a moment: these still hold
// the louder bass when the sound comes back up. So another room is made in 10 ms, with a
// little more than it needs while the filters move, and the sound comes back to where it should
// be only when they have come to rest. Standing still it is `audio::gain`, bit for bit.
#pragma once
#include <algorithm>
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/audio/effects.hpp>
#include <vtr/audio/error.hpp>

struct turned_down {
  vtr::audio::decibels by{0}; // 0 or more

  friend constexpr bool operator==(const turned_down&, const turned_down&) = default;
  [[nodiscard]] static constexpr const char* name() noexcept { return "room for the bass"; }
  template <unsigned Room>
  class running;
};

// For a chain, whose calls these are.
template <unsigned Room>
class turned_down::running {
public:
  std::expected<void, vtr::audio::error> start(const turned_down& how, double rate,
                                               unsigned channels) noexcept {
    if (!(how.by.value >= 0))
      return std::unexpected(vtr::audio::error::setting);
    now_ = wanted_ = (-how.by).factor();
    rate_ = rate;
    channels_ = channels;
    return {};
  }
  std::expected<void, vtr::audio::error> change(const turned_down& how) noexcept {
    if (!(how.by.value >= 0))
      return std::unexpected(vtr::audio::error::setting);
    const double to = (-how.by).factor();
    if (to == wanted_)
      return {};
    // From the settings, not from where a turn before this one has just got to: many small turns
    // go no lower than a large one.
    const double low = std::min(now_, std::min(wanted_, to) * a_little_more);
    wanted_ = to;
    aim(low, down_seconds);
    waits_ = frames(rest_seconds);
    return {};
  }
  void process(std::span<double> frames) noexcept {
    for (; !frames.empty() && now_ != wanted_; frames = frames.subspan(channels_)) {
      one_on();
      for (double& sample : frames.first(channels_))
        sample *= now_;
    }
    for (double& sample : frames)
      sample *= now_;
  }
  void settle() noexcept {}

private:
  // A full-scale tone was up to 1.45 dB over it while the bass got deeper, and for up to 0.42
  // seconds after the turn: another bass is heard after a quarter of a second, and only then the
  // movement goes on.
  static constexpr double a_little_more = 0.83, down_seconds = 0.01, rest_seconds = 0.5,
                          up_seconds = 0.2;

  std::uint32_t frames(double seconds) const noexcept {
    return static_cast<std::uint32_t>(std::max(1.0, rate_ * seconds));
  }
  void aim(double to, double seconds) noexcept {
    to_ = to;
    left_ = frames(seconds);
    step_ = (to - now_) / left_;
  }
  // First down, then the wait, then up to what is wanted.
  void one_on() noexcept {
    if (left_ > 0) {
      now_ = --left_ == 0 ? to_ : now_ + step_;
    } else if (--waits_ == 0) {
      aim(wanted_, up_seconds);
    }
  }

  double now_ = 1, wanted_ = 1; // where the gain is, and where it goes in the end
  double to_ = 1, step_ = 0;    // where it goes first
  double rate_ = 1;
  std::uint32_t left_ = 0, waits_ = 1; // frames until it is at `to_`, and then until it goes on
  unsigned channels_ = 1;
};
