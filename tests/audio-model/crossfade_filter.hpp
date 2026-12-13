// Explicit optional verification policy. Two caller-provided state/scratch banks;
// ordinary frame_filter has none of these transition fields or recurring work.
#pragma once
#include "frame_filter.hpp"
#include <array>

namespace test_model {
struct crossfade_filter {
  std::array<frame_filter, 2> banks;
  std::size_t channels = 0, active = 0, duration = 0, position = 0;

  static std::expected<storage, error_detail> requirements(std::size_t c, std::size_t s) noexcept {
    const auto base = test_model::requirements(c, s);
    if (!base)
      return std::unexpected(base.error());
    constexpr auto max = std::numeric_limits<std::size_t>::max();
    if (base->state_count > max / sizeof(section_state) / 2 ||
        base->scratch_count > max / sizeof(double) / 2)
      return std::unexpected(error_detail{error_code::size_overflow});
    return storage{2 * base->state_count, 2 * base->scratch_count};
  }
  outcome bind(std::span<const section> co, std::size_t c, std::span<section_state> state,
               std::span<double> work, double bound) noexcept {
    const auto r = requirements(c, co.size());
    if (!r)
      return std::unexpected(r.error());
    if (state.size() < r->state_count)
      return std::unexpected(error_detail{error_code::short_state});
    if (work.size() < r->scratch_count)
      return std::unexpected(error_detail{error_code::short_scratch});
    if ((r->state_count && !state.data()) || !work.data())
      return std::unexpected(error_detail{error_code::short_state});
    if (overlaps(state.data(), r->state_bytes(), work.data(), r->scratch_bytes()) ||
        overlaps(state.data(), r->state_bytes(), co.data(), co.size_bytes()) ||
        overlaps(work.data(), r->scratch_bytes(), co.data(), co.size_bytes()))
      return std::unexpected(error_detail{error_code::alias});
    const auto count = r->state_count / 2;
    const auto s0 = state.first(count), s1 = state.subspan(count, count);
    const auto w0 = work.first(c), w1 = work.subspan(c, c);
    if (auto result = frame_filter::check_binding(co, c, s0, w0, bound); !result)
      return result;
    if (auto result = frame_filter::check_binding(co, c, s1, w1, bound); !result)
      return result;
    // Both complete checks precede any caller-state mutation.
    banks[0].bind(co, c, s0, w0, bound);
    banks[1].bind(co, c, s1, w1, bound);
    channels = c;
    active = duration = position = 0;
    return {};
  }
  std::size_t transition_remaining() const noexcept { return duration - position; }
  void reset() noexcept {
    for (auto& bank : banks) {
      bank.coefficients = banks[active].coefficients;
      bank.reset();
    }
    duration = position = 0;
  }
  outcome check_candidate(std::span<const section> co) const noexcept {
    if (!channels)
      return std::unexpected(error_detail{error_code::unbound});
    if (co.size() != banks[active].coefficients.size())
      return std::unexpected(error_detail{error_code::topology_change});
    for (const auto& bank : banks)
      if (auto result =
              frame_filter::check_binding(co, channels, bank.state, bank.scratch, bank.input_bound);
          !result)
        return result;
    return {};
  }
  outcome replace_reset(std::span<const section> co) noexcept {
    if (duration)
      return std::unexpected(error_detail{error_code::transition_busy});
    if (auto result = check_candidate(co); !result)
      return result;
    for (auto& bank : banks) {
      bank.coefficients = co;
      bank.reset();
    }
    return {};
  }
  outcome transition_to(std::span<const section> co, std::size_t frames) noexcept {
    if (duration)
      return std::unexpected(error_detail{error_code::transition_busy});
    if (frames < 2)
      return std::unexpected(error_detail{error_code::invalid_duration});
    if (auto result = check_candidate(co); !result)
      return result;
    if (std::equal(co.begin(), co.end(), banks[active].coefficients.begin())) {
      for (auto& bank : banks)
        bank.coefficients = co;
      return {}; // Adopt replacement table, preserve numeric state and audio.
    }
    auto& pending = banks[1 - active];
    pending.coefficients = co;
    pending.reset();
    duration = frames;
    position = 0;
    return {};
  }
  outcome check_views(std::span<const float> input, std::span<float> output) const noexcept {
    for (const auto& bank : banks)
      if (auto result = bank.check_views(input, output); !result)
        return result;
    return {};
  }
  outcome admit(std::span<const float> input) const noexcept { return banks[active].admit(input); }
  outcome render(std::span<const float> input) noexcept {
    if (!channels)
      return std::unexpected(error_detail{error_code::unbound});
    auto& source = banks[active];
    if (auto result = source.render(input); !result)
      return result;
    if (!duration)
      return {};
    auto& target = banks[1 - active];
    if (auto result = target.render(input); !result)
      return result;
    if (position == duration - 1) {
      const auto old = active;
      active = 1 - active;
      banks[old].coefficients = banks[active].coefficients; // End old-plan borrow now.
      duration = position = 0;
      return {};
    }
    if (position != 0) {
      const double weight = static_cast<double>(position) / static_cast<double>(duration - 1);
      for (std::size_t c = 0; c < channels; ++c) {
        const double mixed = (1 - weight) * source.scratch[c] + weight * target.scratch[c];
        if (!std::isfinite(mixed))
          return std::unexpected(error_detail{error_code::arithmetic_overflow, c});
        source.scratch[c] = mixed;
      }
    }
    ++position;
    return {};
  }
  outcome commit(std::span<float> output) const noexcept { return banks[active].commit(output); }
  void on_drained() noexcept {
    // No further samples can finish this fade. Discard its target and its borrow
    // without extra state scans/work; reset starts the active source afresh.
    banks[1 - active].coefficients = banks[active].coefficients;
    duration = position = 0;
  }
};
} // namespace test_model
