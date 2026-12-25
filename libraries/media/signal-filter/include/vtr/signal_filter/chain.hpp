// Sections one after the other that keep what they remember, so that a program calls them
// with a sample and gets a sample (decision 0247 item 9):
//
//   chain<1> clean{*filter_design::notch(500, {.hz = 50, .q = 5})};
//   const double shown = clean(measured);
//
// One chain is one stream of samples: stereo takes two. A call allocates nothing, throws
// nothing and does the same work for each sample. A sample that is no number is taken for
// silence and counted, and so is a sum that grows beyond `double`: what comes out is always
// finite, and nothing has to be reset.
#pragma once
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <vtr/core/failure.hpp>
#include <vtr/signal_filter/section.hpp>

namespace vtr::signal_filter {
// The error domain of `section_error`, for what `chain`'s constructor throws.
inline constexpr error_domain section_error_domain{
    "signal-filter",
    [](std::uint16_t detail) noexcept { return describe(static_cast<section_error>(detail)); }};
constexpr const error_domain& domain_of(section_error) noexcept { return section_error_domain; }
constexpr errc to_errc(section_error) noexcept { return errc::invalid_argument; }

// `Sections` sections in a row, with their memory inside.
template <std::size_t Sections>
class chain {
public:
  // Throws: `invalid_argument` for a section that `validate` refuses, with its error.
  explicit chain(const std::array<section_coefficients, Sections>& sections) : sections_(sections) {
    for (const auto& one : sections)
      if (const auto good = validate(one); !good)
        raise<invalid_argument>(good.error());
  }
  template <std::same_as<section_coefficients>... Each>
    requires(sizeof...(Each) == Sections)
  explicit chain(const Each&... each)
      : chain(std::array<section_coefficients, Sections>{each...}) {}

  // The next sample, filtered.
  double operator()(double sample) noexcept {
    if (!fmath::isfinite(sample)) {
      sample = 0;
      ++replaced_;
    }
    for (std::size_t i = 0; i < Sections; ++i) {
      auto done = evaluate(sections_[i], states_[i], sample);
      if (!finite(done)) {
        ++replaced_;
        done = {};
        history_[i] = {};
      }
      states_[i] = done.next;
      record(history_[i], sample, done.output);
      sample = done.output;
    }
    // A sound that dies away ends in numbers so small that a processor is slow with them.
    if (++count_ % 64 == 0)
      for (auto& state : states_) {
        state.z1 = fmath::fabs(state.z1) < 1e-60 ? 0 : state.z1;
        state.z2 = fmath::fabs(state.z2) < 1e-60 ? 0 : state.z2;
      }
    return sample;
  }

  // Goes on with other sections from the next sample, keeping the last two samples of each
  // (`project_state`). There is no step where the old and the new do the same to the sound,
  // as two notches do for all but their own pitches. What the new filter takes away it has
  // to learn first: a notch that is moved lets the hum through for its own settling time.
  // For sound, use `audio::chain`, which settles the new filter before it is heard.
  // On an error (`validate`'s, or `arithmetic_overflow`) the old filter goes on.
  [[nodiscard]] std::expected<void, section_error>
  change(const std::array<section_coefficients, Sections>& sections) noexcept {
    std::array<section_state, Sections> next;
    for (std::size_t i = 0; i < Sections; ++i) {
      const auto state = project_state(sections[i], history_[i]);
      if (!state)
        return std::unexpected(state.error());
      next[i] = *state;
    }
    sections_ = sections;
    states_ = next;
    return {};
  }

  // Forgets the sound so far, as if the filter were new. The count stays.
  void reset() noexcept {
    states_ = {};
    history_ = {};
  }
  // Samples so far that were no numbers, or grew beyond `double`.
  [[nodiscard]] std::uint64_t replaced() const noexcept { return replaced_; }

private:
  std::array<section_coefficients, Sections> sections_;
  std::array<section_state, Sections> states_{};
  std::array<section_history, Sections> history_{}; // for `change`
  std::uint64_t replaced_ = 0;
  unsigned count_ = 0; // of samples, for the 64th
};
template <std::same_as<section_coefficients>... Each>
chain(const Each&...) -> chain<sizeof...(Each)>;
} // namespace vtr::signal_filter
