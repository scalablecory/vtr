// "Play it with these filters now", as one call, with all memory inside (decision 0247 item
// 18):
//
//   switcher<1, 2> radio;                 // one filter, in stereo
//   radio.play({warm});                   // the first one is heard at once
//   radio.process(block);                 // in place
//   radio.play({voice});                  // and each later one is faded to
//
// It holds two effects and a `processor` over them. New filters run unheard until they have
// settled, which it works out from them, and are then faded to. A wish that comes during a
// change waits for its end, and the last one wins. The same calls at the same frames give the
// same samples, whatever the blocks. No allocation, nothing thrown; single-threaded.
//
// `audio`'s chain does the same for effects by name. This one is for programs that stay with
// this library.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>
#include <span>
#include <vtr/audio_transition/processor.hpp>
#include <vtr/signal_filter/settling.hpp>

namespace vtr::audio_transition {
// As a number of unheard frames: as many as the filters need until they have settled.
inline constexpr std::size_t until_settled = static_cast<std::size_t>(-1);
// The most that `until_settled` can be: 10 seconds at 48 kHz.
inline constexpr std::size_t most_unheard_frames = 480000;

// How a `switcher` plays and changes. New filters run unheard at first, and are then faded to.
struct playing {
  double strength = 1;           // how much of the filters is heard, from 0 to 1
  double gain = 1;               // how much louder all of it is, not in decibels
  std::size_t fade_frames = 480; // 2 or more; 10 ms at 48 kHz
  // Seven time constants of the slowest filter, or a number of the program's own.
  std::size_t unheard_frames = until_settled;
};

// Plays `Channels` channels through `Sections` filters that can be exchanged. It holds
// addresses of its own parts, so it is neither copied nor moved.
template <std::size_t Sections, std::size_t Channels, shape Shape = shape::linear>
class switcher {
  static_assert(Sections > 0 && Channels > 0);

public:
  using filters = std::array<audio_process::section_coefficients, Sections>;
  using bank = audio_process::basic_cascade<audio_process::no_stage, double>;
  using fault = typename processor<bank, Shape>::fault;

  switcher() = default;
  explicit switcher(playing how) noexcept : how_(how) {}

  // The first filters are heard from the next frame on; later ones are faded to. During a
  // change they wait, and take the place of others that wait. What sounds like that which is
  // heard, or is on its way, changes nothing.
  // Errors, and the old filters go on: `not_ready` for a filter that grows without end or is
  // not finite, `invalid_parameter` for a strength, a gain or a fade that cannot be, and the
  // code of an earlier failure.
  std::expected<void, error> play(const filters& what) noexcept {
    if (sound_.lifecycle() == phase::failed)
      return std::unexpected(sound_.last_fault().code);
    if (how_.fade_frames < 2)
      return std::unexpected(error::invalid_parameter);
    if (!std::ranges::all_of(
            what, [](const auto& one) { return signal_filter::validate(one).has_value(); }))
      return std::unexpected(error::not_ready);
    if (sound_.target_bank() == nullptr)
      return begin(what);
    waits_ = true; // if it is the one that is on its way, the processor will say `unchanged`
    wish_ = what;
    return {};
  }

  // Changes a block in place. A failure stays until `reset`: `unbound` before the first
  // `play`, `malformed_view` for a block that is not whole frames, `nonfinite_input` for a
  // sample that is no number, and what the filters themselves report.
  std::expected<void, fault> process(std::span<float> block) noexcept {
    while (true) {
      // Up to the end of a change, if something waits for it.
      const std::size_t most = waits_ ? left_ : block.size() / Channels;
      const auto done = sound_.process(block, block, most);
      if (done.why == audio_process::reason::failed)
        return std::unexpected(*done.detail);
      left_ -= std::min(left_, done.produced);
      block = block.subspan(done.produced * Channels);
      if (waits_ && left_ == 0) {
        waits_ = false;
        if (const auto next = begin(wish_); !next)
          return std::unexpected(fault{next.error()});
      }
      if (block.empty())
        return {};
    }
  }

  // Forgets the sound so far, a change, what waits and a failure. The filters that were heard
  // last go on.
  void reset() noexcept {
    sound_.reset();
    waits_ = false;
    left_ = 0;
  }
  // Whether a change is under way.
  [[nodiscard]] bool changing() const noexcept { return sound_.target_bank() != nullptr; }

private:
  // An effect with its memory.
  struct slot {
    bank effect;
    filters filter{};
    audio_process::workspace<Sections, Channels> memory;
  };
  // The one that is not heard, or is on its way.
  slot& idle() noexcept {
    return sound_.active_bank() == &slots_[0].effect ? slots_[1] : slots_[0];
  }
  std::expected<void, error> begin(const filters& what) noexcept {
    slot& next = idle();
    next.effect.unbind();
    next.filter = what;
    if (!next.effect.bind(next.filter, Channels, next.memory, how_.strength, how_.gain))
      return std::unexpected(error::invalid_parameter);
    if (sound_.active_bank() == nullptr)
      return sound_.bind(next.effect, Channels, {from_, to_});
    const options change{how_.fade_frames, unheard(what)};
    const auto done = sound_.transition_to(next.effect, change);
    if (!done)
      return std::unexpected(done.error());
    if (*done == admission::accepted)
      left_ = change.warmup_frames + change.fade_frames;
    return {};
  }
  // How many frames filters run before they are heard.
  [[nodiscard]] std::size_t unheard(const filters& what) const noexcept {
    if (how_.unheard_frames != until_settled)
      return how_.unheard_frames;
    const double frames = signal_filter::settled_times * signal_filter::time_constant(what);
    return static_cast<std::size_t>(std::min(frames, static_cast<double>(most_unheard_frames)));
  }

  playing how_{};
  std::array<slot, 2> slots_;
  std::array<double, Channels> from_{}, to_{}; // a frame of each effect
  processor<bank, Shape> sound_;
  std::size_t left_ = 0; // frames until the change is over
  filters wish_{};
  bool waits_ = false; // `wish_` is to be begun then
};
} // namespace vtr::audio_transition
