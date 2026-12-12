// Verification driver: frame progress, explicit lifecycle, EOF and bounded drain.
// Numerical arithmetic and frame conversion live in the selected frame processor.
#pragma once
#include "frame_filter.hpp"

namespace test_model {
enum class stream_phase { unbound, open, draining, drained, failed };
enum class reason { need_input, need_output, yielded, done, failure };
struct report {
  std::size_t consumed, produced;
  reason why;
  error_detail fault{};
};
template <class Frames = frame_filter>
struct stream_driver {
  Frames frames;
  std::size_t tail_limit = 0, remaining = 0;
  std::uint64_t accepted = 0;
  stream_phase phase = stream_phase::unbound;
  error_detail last_error{};

  outcome bind(std::span<const section> co, std::size_t c, std::span<section_state> state,
               std::span<double> work, double bound, std::size_t tail = 0) noexcept {
    if (auto result = frames.bind(co, c, state, work, bound); !result)
      return result;
    tail_limit = tail;
    remaining = 0;
    accepted = 0;
    phase = stream_phase::open;
    last_error = {};
    return {};
  }
  void reset() noexcept {
    frames.reset();
    remaining = 0;
    accepted = 0;
    last_error = {};
    phase = frames.channels ? stream_phase::open : stream_phase::unbound;
  }
  void unbind() noexcept { *this = stream_driver{}; }
  outcome replace_reset(std::span<const section> co) noexcept {
    if (phase != stream_phase::open)
      return std::unexpected(error_detail{error_code::invalid_lifecycle});
    return frames.replace_reset(co);
  }
  outcome transition_to(std::span<const section> co, std::size_t duration) noexcept
    requires requires(Frames& f) { f.transition_to(co, duration); }
  {
    if (phase != stream_phase::open)
      return std::unexpected(error_detail{error_code::invalid_lifecycle});
    if (duration > std::numeric_limits<std::uint64_t>::max() - accepted)
      return std::unexpected(error_detail{error_code::counter_overflow});
    return frames.transition_to(co, duration);
  }
  report step(std::span<const float> input, std::span<float> output, bool final,
              std::size_t budget) noexcept {
    std::size_t consumed = 0, produced = 0;
    auto fail = [&](error_detail fault) {
      phase = stream_phase::failed;
      last_error = fault;
      return report{consumed, produced, reason::failure, fault};
    };
    if (phase == stream_phase::failed)
      return {0, 0, reason::failure, last_error};
    if (phase == stream_phase::unbound)
      return fail({error_code::unbound});
    if (auto result = frames.check_views(input, output); !result)
      return fail(result.error());
    if (phase != stream_phase::open && !input.empty())
      return fail({error_code::input_closed});
    if (phase == stream_phase::drained)
      return {0, 0, reason::done};
    if (budget == 0)
      return {0, 0, reason::yielded};
    const auto in_frames = input.size() / frames.channels,
               out_frames = output.size() / frames.channels;
    while (true) {
      const bool real = consumed < in_frames;
      if (!real) {
        if (phase == stream_phase::open && final) {
          phase = stream_phase::draining;
          remaining = tail_limit;
        }
        if (phase == stream_phase::draining && remaining == 0) {
          if constexpr (requires(Frames& f) { f.on_drained(); })
            frames.on_drained();
          phase = stream_phase::drained;
          return {consumed, produced, reason::done};
        }
        if (phase == stream_phase::open)
          return {consumed, produced, reason::need_input};
      }
      if (budget == 0)
        return {consumed, produced, reason::yielded};
      if (produced == out_frames)
        return {consumed, produced, reason::need_output};
      const auto frame = real ? input.subspan(consumed * frames.channels, frames.channels)
                              : std::span<const float>{};
      if (real) {
        if (auto result = frames.admit(frame); !result)
          return fail(result.error());
        if (accepted == std::numeric_limits<std::uint64_t>::max())
          return fail({error_code::counter_overflow});
        ++consumed;
        ++accepted;
      }
      if (auto result = frames.render(frame); !result)
        return fail(result.error());
      if (auto result = frames.commit(output.subspan(produced * frames.channels, frames.channels));
          !result)
        return fail(result.error());
      ++produced;
      --budget;
      if (!real)
        --remaining;
    }
  }
};
using model = stream_driver<>;
} // namespace test_model
