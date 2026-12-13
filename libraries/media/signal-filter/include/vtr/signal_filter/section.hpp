// Normalized second-order sections. Denominator: 1 + a1*z^-1 + a2*z^-2.
// State belongs to the caller. No allocation, audio formats, clocks or I/O.
#pragma once

#include <expected>
#include <vtr/fmath/fmath.hpp>

namespace vtr::signal_filter {

struct section_coefficients {
  double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
  friend constexpr bool operator==(const section_coefficients&,
                                   const section_coefficients&) = default;
};
struct section_state {
  double z1 = 0, z2 = 0;
  friend constexpr bool operator==(const section_state&, const section_state&) = default;
};
struct section_history {
  double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
};
enum class section_error {
  nonfinite_coefficients,
  unstable_poles,
  nonfinite_input,
  nonfinite_state,
  nonfinite_history,
  arithmetic_overflow
};
struct section_evaluation {
  double output;
  section_state next;
};

constexpr std::expected<void, section_error> validate(const section_coefficients& c) noexcept {
  if (!fmath::isfinite(c.b0) || !fmath::isfinite(c.b1) || !fmath::isfinite(c.b2) ||
      !fmath::isfinite(c.a1) || !fmath::isfinite(c.a2))
    return std::unexpected(section_error::nonfinite_coefficients);
  if (!(fmath::fabs(c.a2) < 1))
    return std::unexpected(section_error::unstable_poles);
  // Strict Jury test: |a1| < exact(1+a2). Fast-two-sum retains the rounding
  // residual because |1| >= |a2|. Do not turn this into a rounded bound alone:
  // near a pole at one that can reject valid adjacent coefficients.
  const double bound = 1 + c.a2;
  const double residual = c.a2 - (bound - 1);
  const double magnitude = fmath::fabs(c.a1);
  if (!(magnitude < bound || (magnitude == bound && residual > 0)))
    return std::unexpected(section_error::unstable_poles);
  return {};
}

// Pure arithmetic path: returns the candidate output/state without mutation.
// IEEE operations are evaluated as written; arbitrary arguments can yield Inf/NaN.
// A prepared caller can validate coefficients once and check each candidate with
// finite(), avoiding repeated coefficient checks without changing the recurrence.
constexpr section_evaluation evaluate(const section_coefficients& c, section_state s,
                                      double x) noexcept {
  const double output = c.b0 * x + s.z1;
  return {output, {(c.b1 * x - c.a1 * output) + s.z2, c.b2 * x - c.a2 * output}};
}
constexpr bool finite(const section_evaluation& r) noexcept {
  return fmath::isfinite(r.output) && fmath::isfinite(r.next.z1) && fmath::isfinite(r.next.z2);
}

// Checked convenience path. Rejection never mutates state, including overflow.
constexpr std::expected<double, section_error> advance(const section_coefficients& c,
                                                       section_state& s, double input) noexcept {
  if (const auto valid = validate(c); !valid)
    return std::unexpected(valid.error());
  if (!fmath::isfinite(input))
    return std::unexpected(section_error::nonfinite_input);
  if (!fmath::isfinite(s.z1) || !fmath::isfinite(s.z2))
    return std::unexpected(section_error::nonfinite_state);
  const auto r = evaluate(c, s, input);
  if (!finite(r))
    return std::unexpected(section_error::arithmetic_overflow);
  s = r.next;
  return r.output;
}

constexpr void record(section_history& h, double input, double output) noexcept {
  h = {input, h.x1, output, h.y1};
}

// Project two input/output history samples into the new DF2T coordinates.
// This satisfies the new recurrence with the supplied past samples; it is not
// a claim of click-free switching or equivalence to a physical moving circuit.
// History is optional caller data: ordinary section evaluation stores none.
constexpr std::expected<section_state, section_error> project_state(const section_coefficients& c,
                                                                    section_history h) noexcept {
  if (const auto valid = validate(c); !valid)
    return std::unexpected(valid.error());
  if (!fmath::isfinite(h.x1) || !fmath::isfinite(h.x2) || !fmath::isfinite(h.y1) ||
      !fmath::isfinite(h.y2))
    return std::unexpected(section_error::nonfinite_history);
  const section_state next{((c.b1 * h.x1 - c.a1 * h.y1) + c.b2 * h.x2) - c.a2 * h.y2,
                           c.b2 * h.x1 - c.a2 * h.y1};
  if (!fmath::isfinite(next.z1) || !fmath::isfinite(next.z2))
    return std::unexpected(section_error::arithmetic_overflow);
  return next;
}

} // namespace vtr::signal_filter
