// "Play it with these filters now", as one call, with all memory inside (decision 0247 item
// 18):
//
//   switcher<1, 2> radio;                 // one filter, in stereo
//   radio.play({warm});                   // the first one is heard at once
//   radio.process(block);                 // in place
//   radio.play({voice});                  // and each later one is faded to
//
// It holds two effects and a `processor` over them. A wish that comes during a change waits
// for its end, and the last one wins. The same calls at the same frames give the same
// samples, whatever the blocks. No allocation, nothing thrown; single-threaded.
//
// `audio`'s chain does the same for effects by name, and works out by itself how long a filter
// needs to settle. This one is for programs that stay with this library.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>
#include <span>
#include <vtr/audio_transition/processor.hpp>

namespace vtr::audio_transition {
// How a `switcher` plays and changes.
struct playing {
  double strength = 1; // how much of the filters is heard, from 0 to 1
  double gain = 1;     // how much louder all of it is, not in decibels
  // The new filters run unheard for the second, so that they have settled, and are then faded
  // to. Filters for the deepest bass need longer than these 10 ms at 48 kHz.
  options change{.fade_frames = 480, .warmup_frames = 480};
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
    if (how_.change.fade_frames < 2)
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
    const auto done = sound_.transition_to(next.effect, how_.change);
    if (!done)
      return std::unexpected(done.error());
    if (*done == admission::accepted)
      left_ = how_.change.warmup_frames + how_.change.fade_frames;
    return {};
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
