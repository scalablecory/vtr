// Verification adapter: float32 channel frames around the independently shipped
// signal-filter kernel. No EOF, timeline or scheduling responsibilities here.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <span>
#include <vtr/signal_filter/section.hpp>

namespace test_model {
namespace sf = vtr::signal_filter;
using section = sf::section_coefficients;
using section_state = sf::section_state;

enum class error_code {
  none,
  unbound,
  invalid_channels,
  size_overflow,
  short_state,
  short_scratch,
  alias,
  invalid_bound,
  nonfinite_coefficients,
  unstable_coefficients,
  malformed_view,
  input_nonfinite,
  input_out_of_range,
  arithmetic_overflow,
  output_out_of_range,
  input_closed,
  counter_overflow,
  invalid_lifecycle,
  topology_change,
  invalid_duration,
  transition_busy
};
inline constexpr auto no_index = std::numeric_limits<std::size_t>::max();
struct error_detail {
  error_code code = error_code::none;
  std::size_t channel = no_index, section_index = no_index;
  friend constexpr bool operator==(const error_detail&, const error_detail&) = default;
};
using outcome = std::expected<void, error_detail>;
struct storage {
  std::size_t state_count, scratch_count;
  std::size_t state_bytes() const noexcept { return state_count * sizeof(section_state); }
  std::size_t scratch_bytes() const noexcept { return scratch_count * sizeof(double); }
};
inline std::expected<storage, error_detail> requirements(std::size_t channels,
                                                         std::size_t sections) noexcept {
  constexpr auto max = std::numeric_limits<std::size_t>::max();
  if (channels == 0)
    return std::unexpected(error_detail{error_code::invalid_channels});
  if (channels > max / sizeof(double) || sections > max / sizeof(section_state) / channels ||
      sections > max / sizeof(section))
    return std::unexpected(error_detail{error_code::size_overflow});
  return storage{channels * sections, channels};
}
inline bool overlaps(const void* a, std::size_t an, const void* b, std::size_t bn) noexcept {
  if (an == 0 || bn == 0)
    return false;
  const auto x = reinterpret_cast<std::uintptr_t>(a), y = reinterpret_cast<std::uintptr_t>(b);
  return x <= y ? y - x < an : x - y < bn;
}
inline outcome validate_sections(std::span<const section> coefficients) noexcept {
  for (std::size_t i = 0; i < coefficients.size(); ++i) {
    const auto result = sf::validate(coefficients[i]);
    if (!result)
      return std::unexpected(error_detail{result.error() == sf::section_error::unstable_poles
                                              ? error_code::unstable_coefficients
                                              : error_code::nonfinite_coefficients,
                                          no_index, i});
  }
  return {};
}

struct frame_filter {
  std::span<const section> coefficients;
  std::span<section_state> state;
  std::span<double> scratch;
  std::size_t channels = 0;
  double input_bound = 0;

  static outcome check_binding(std::span<const section> co, std::size_t c,
                               std::span<section_state> s, std::span<double> work,
                               double bound) noexcept {
    const auto r = requirements(c, co.size());
    if (!r)
      return std::unexpected(r.error());
    if (!(bound > 0) || !std::isfinite(bound))
      return std::unexpected(error_detail{error_code::invalid_bound});
    if (s.size() < r->state_count || (r->state_count && !s.data()))
      return std::unexpected(error_detail{error_code::short_state});
    if (work.size() < r->scratch_count || !work.data())
      return std::unexpected(error_detail{error_code::short_scratch});
    if ((!co.empty() && !co.data()) ||
        overlaps(s.data(), r->state_bytes(), work.data(), r->scratch_bytes()) ||
        overlaps(s.data(), r->state_bytes(), co.data(), co.size_bytes()) ||
        overlaps(work.data(), r->scratch_bytes(), co.data(), co.size_bytes()))
      return std::unexpected(error_detail{error_code::alias});
    return validate_sections(co);
  }
  outcome bind(std::span<const section> co, std::size_t c, std::span<section_state> s,
               std::span<double> work, double bound) noexcept {
    if (auto result = check_binding(co, c, s, work, bound); !result)
      return result;
    const auto r = *requirements(c, co.size());
    coefficients = co;
    channels = c;
    state = s.first(r.state_count);
    scratch = work.first(c);
    input_bound = bound;
    reset();
    return {};
  }
  void reset() noexcept { std::fill(state.begin(), state.end(), section_state{}); }
  outcome replace_reset(std::span<const section> co) noexcept {
    if (co.size() != coefficients.size())
      return std::unexpected(error_detail{error_code::topology_change});
    if (auto result = check_binding(co, channels, state, scratch, input_bound); !result)
      return result;
    coefficients = co;
    reset();
    return {};
  }
  outcome check_views(std::span<const float> input, std::span<float> output) const noexcept {
    if (!channels)
      return std::unexpected(error_detail{error_code::unbound});
    if (input.size() > std::numeric_limits<std::size_t>::max() / sizeof(float) ||
        output.size() > std::numeric_limits<std::size_t>::max() / sizeof(float))
      return std::unexpected(error_detail{error_code::size_overflow});
    if (input.size() % channels || output.size() % channels || (!input.empty() && !input.data()) ||
        (!output.empty() && !output.data()))
      return std::unexpected(error_detail{error_code::malformed_view});
    if ((input.data() != output.data() &&
         overlaps(input.data(), input.size_bytes(), output.data(), output.size_bytes())) ||
        overlaps(input.data(), input.size_bytes(), state.data(), state.size_bytes()) ||
        overlaps(output.data(), output.size_bytes(), state.data(), state.size_bytes()) ||
        overlaps(input.data(), input.size_bytes(), scratch.data(), scratch.size_bytes()) ||
        overlaps(output.data(), output.size_bytes(), scratch.data(), scratch.size_bytes()) ||
        overlaps(output.data(), output.size_bytes(), coefficients.data(),
                 coefficients.size_bytes()))
      return std::unexpected(error_detail{error_code::alias});
    return {};
  }
  outcome admit(std::span<const float> input) const noexcept {
    if (!channels)
      return std::unexpected(error_detail{error_code::unbound});
    if (input.size() != channels)
      return std::unexpected(error_detail{error_code::malformed_view});
    for (std::size_t c = 0; c < channels; ++c) {
      if (!std::isfinite(input[c]))
        return std::unexpected(error_detail{error_code::input_nonfinite, c});
      if (std::abs(static_cast<double>(input[c])) > input_bound)
        return std::unexpected(error_detail{error_code::input_out_of_range, c});
    }
    return {};
  }
  // The stream driver has admitted the frame. Empty input synthesizes one zero
  // frame during drain. State may advance on failure; external output is untouched.
  outcome render(std::span<const float> input) noexcept {
    if (!channels)
      return std::unexpected(error_detail{error_code::unbound});
    if (!input.empty() && input.size() != channels)
      return std::unexpected(error_detail{error_code::malformed_view});
    for (std::size_t c = 0; c < channels; ++c) {
      double x = input.empty() ? 0. : input[c];
      for (std::size_t i = 0; i < coefficients.size(); ++i) {
        auto& previous = state[c * coefficients.size() + i];
        const auto result = sf::evaluate(coefficients[i], previous, x);
        if (!sf::finite(result))
          return std::unexpected(error_detail{error_code::arithmetic_overflow, c, i});
        previous = result.next;
        x = result.output;
      }
      scratch[c] = x;
    }
    return {};
  }
  outcome commit(std::span<float> output) const noexcept {
    if (!channels)
      return std::unexpected(error_detail{error_code::unbound});
    if (output.size() != channels)
      return std::unexpected(error_detail{error_code::malformed_view});
    for (std::size_t c = 0; c < channels; ++c)
      if (!std::isfinite(scratch[c]) || std::abs(scratch[c]) > std::numeric_limits<float>::max())
        return std::unexpected(error_detail{error_code::output_out_of_range, c});
    for (std::size_t c = 0; c < channels; ++c)
      output[c] = static_cast<float>(scratch[c]);
    return {};
  }
};
} // namespace test_model
