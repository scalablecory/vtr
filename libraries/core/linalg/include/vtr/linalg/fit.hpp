// Fits: the line, the curve or the mixture of several inputs that misses the measured points
// the least (the smallest sum of squared misses).
//
//   const auto scale = fit_line(readings, grams, {.typical_miss_below = 2}); // grams
//   if (scale)
//     (*scale)(104310); // the grams at another reading
//
// In one call for points that lie there: two vector<N>, or two spans of one length. Or a
// point at a time with line_fitter, polynomial_fitter<Degree> and linear_fitter<Inputs>,
// which keep a small triangle of numbers, not the points.
//
// There is no fit, and so no value, when
// - the points do not determine it: fewer than there are unknowns, or all at one place;
// - a value is a NaN or infinite, a weight is below 0, or a result is too large;
// - it misses the points by as much as `typical_miss_below`, or more.
//
// Everything is counted from the first point, so points far from 0 (times in milliseconds
// since 1970) keep their digits; not with `through_zero`, which counts from 0. Nothing
// allocates and nothing throws; all of it works in constants.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <optional>
#include <span>
#include <vtr/core/panic.hpp>
#include <vtr/fmath/sqrt.hpp>
#include <vtr/linalg/detail/least_squares.hpp>
#include <vtr/linalg/linalg.hpp>

namespace vtr::linalg {

// What every fit can be asked for.
struct fit_options {
  // No value for a fit whose typical_miss() is this or more: in the unit of the results. As
  // many points as unknowns are always met exactly, which says nothing: a limit refuses that,
  // too.
  double typical_miss_below = fmath::inf;
  // The fit has no offset: its result is 0 where the input is.
  bool through_zero = false;
};

// Of each fit: `typical_miss()` is how far it misses the points that it was made from, in the
// unit of the results: the root of (the squared misses' sum over (points less unknowns)). With
// weights, each square times its weight, and the weights' sum in place of the points' count:
// give an ordinary point the weight 1. Infinite when there are no more points than unknowns, or
// their weights add up to no more. It does not say how wrong one new answer can be.

// result = slope * input + offset. Call it for a result: that keeps its digits when all points
// are far from 0. offset(), the result at 0, does not then.
class line_fit {
public:
  [[nodiscard]] constexpr double operator()(double input) const noexcept {
    return first_result_ + (offset_ + slope_ * (input - first_input_));
  }
  [[nodiscard]] constexpr double slope() const noexcept { return slope_; }
  [[nodiscard]] constexpr double offset() const noexcept { return (*this)(0.0); }
  [[nodiscard]] constexpr double typical_miss() const noexcept { return miss_; }

private:
  friend class line_fitter;
  constexpr line_fit(double first_input, double first_result,
                     const detail::fitted<1>& answer) noexcept
      : first_input_(first_input), first_result_(first_result), slope_(answer.factors[0]),
        offset_(answer.offset), miss_(answer.typical_miss) {}

  double first_input_, first_result_;
  double slope_;
  double offset_; // above first_result_, at first_input_
  double miss_;
};

// result = coefficient(0) + coefficient(1) * input + coefficient(2) * input^2 ... Call it for a
// result; the coefficients lose digits as line_fit's offset() does.
template <std::size_t Degree>
class polynomial_fit {
public:
  [[nodiscard]] constexpr double operator()(double input) const noexcept {
    double sum = factors_[Degree];
    for (std::size_t k = Degree; k-- > 0;)
      sum = sum * (input - first_input_) + factors_[k];
    return first_result_ + sum;
  }
  // For power 0 to Degree; a larger one panics.
  [[nodiscard]] constexpr double coefficient(std::size_t power) const noexcept;
  [[nodiscard]] constexpr double typical_miss() const noexcept { return miss_; }

private:
  template <std::size_t>
  friend class polynomial_fitter;
  constexpr polynomial_fit(double first_input, double first_result,
                           const detail::fitted<Degree>& answer) noexcept;

  double first_input_, first_result_;
  std::array<double, Degree + 1> factors_{}; // of the powers of (input - first_input_)
  double miss_;
};

// result = offset + coefficient(0) * first input + coefficient(1) * second input ... Called
// with as many numbers as there are inputs. offset() loses digits as line_fit's does.
template <std::size_t Inputs>
class linear_fit {
public:
  template <std::convertible_to<double>... Values>
    requires(sizeof...(Values) == Inputs)
  [[nodiscard]] constexpr double operator()(Values... inputs) const noexcept {
    return at({static_cast<double>(inputs)...});
  }
  // For input 0 to Inputs - 1; a larger one panics.
  [[nodiscard]] constexpr double coefficient(std::size_t input) const noexcept {
    if (input >= Inputs)
      vtr::panic("linalg: a fit has no coefficient for this input");
    return factors_[input];
  }
  [[nodiscard]] constexpr double offset() const noexcept { return at({}); }
  [[nodiscard]] constexpr double typical_miss() const noexcept { return miss_; }

private:
  template <std::size_t>
  friend class linear_fitter;
  constexpr linear_fit(const std::array<double, Inputs>& first_inputs, double first_result,
                       const detail::fitted<Inputs>& answer) noexcept
      : first_inputs_(first_inputs), first_result_(first_result), factors_(answer.factors),
        offset_(answer.offset), miss_(answer.typical_miss) {}
  [[nodiscard]] constexpr double at(const std::array<double, Inputs>& inputs) const noexcept;

  std::array<double, Inputs> first_inputs_;
  double first_result_;
  std::array<double, Inputs> factors_;
  double offset_; // above first_result_, at first_inputs_
  double miss_;
};

// Takes the points of a line one at a time. In each fitter a point of weight 4 counts as four
// points at that place, also in typical_miss() (but two points of any weight prove no line);
// one of weight 0 is left out, whatever it is; a weight below 0, a NaN or an infinite one
// leaves no fit.
class line_fitter {
public:
  constexpr explicit line_fitter(const fit_options& options = {}) noexcept
      : options_(options), points_(options.through_zero) {}
  constexpr void add(double input, double result, double weight = 1.0) noexcept;
  // Of the points so far; more may follow.
  [[nodiscard]] constexpr std::optional<line_fit> fit() const noexcept;

private:
  fit_options options_;
  detail::least_squares<1> points_;
  double first_input_ = 0.0, first_result_ = 0.0; // zeros with through_zero
  bool begun_ = false;                            // a first point is set
};

// Takes the points of a curve one at a time.
template <std::size_t Degree>
class polynomial_fitter {
  static_assert(Degree > 0, "linalg: a polynomial of degree 0 is an average");

public:
  constexpr explicit polynomial_fitter(const fit_options& options = {}) noexcept
      : options_(options), points_(options.through_zero) {}
  constexpr void add(double input, double result, double weight = 1.0) noexcept;
  // Of the points so far; more may follow.
  [[nodiscard]] constexpr std::optional<polynomial_fit<Degree>> fit() const noexcept;

private:
  fit_options options_;
  detail::least_squares<Degree> points_;
  double first_input_ = 0.0, first_result_ = 0.0; // zeros with through_zero
  bool begun_ = false;                            // a first point is set
};

// Takes points with several inputs one at a time.
template <std::size_t Inputs>
class linear_fitter {
  static_assert(Inputs > 0, "linalg: a fit has an input");

public:
  constexpr explicit linear_fitter(const fit_options& options = {}) noexcept
      : options_(options), points_(options.through_zero) {}
  constexpr void add(const std::array<double, Inputs>& inputs, double result,
                     double weight = 1.0) noexcept;
  // Of the points so far; more may follow.
  [[nodiscard]] constexpr std::optional<linear_fit<Inputs>> fit() const noexcept;

private:
  fit_options options_;
  detail::least_squares<Inputs> points_;
  std::array<double, Inputs> first_inputs_{}; // zeros with through_zero, as first_result_
  double first_result_ = 0.0;
  bool begun_ = false; // a first point is set
};

// All points at once: inputs[i] belongs to results[i], and weights[i] to both. Spans of
// different lengths panic.
[[nodiscard]] constexpr std::optional<line_fit> fit_line(std::span<const double> inputs,
                                                         std::span<const double> results,
                                                         const fit_options& options = {}) noexcept;
[[nodiscard]] constexpr std::optional<line_fit> fit_line(std::span<const double> inputs,
                                                         std::span<const double> results,
                                                         std::span<const double> weights,
                                                         const fit_options& options = {}) noexcept;
template <std::size_t N>
[[nodiscard]] constexpr std::optional<line_fit> fit_line(const vector<N>& inputs,
                                                         const vector<N>& results,
                                                         const fit_options& options = {}) noexcept;
template <std::size_t N>
[[nodiscard]] constexpr std::optional<line_fit>
fit_line(const vector<N>& inputs, const vector<N>& results, const vector<N>& weights,
         const fit_options& options = {}) noexcept;

// fit_polynomial<2>(inputs, results): a parabola.
template <std::size_t Degree>
[[nodiscard]] constexpr std::optional<polynomial_fit<Degree>>
fit_polynomial(std::span<const double> inputs, std::span<const double> results,
               const fit_options& options = {}) noexcept;
template <std::size_t Degree>
[[nodiscard]] constexpr std::optional<polynomial_fit<Degree>>
fit_polynomial(std::span<const double> inputs, std::span<const double> results,
               std::span<const double> weights, const fit_options& options = {}) noexcept;
template <std::size_t Degree, std::size_t N>
[[nodiscard]] constexpr std::optional<polynomial_fit<Degree>>
fit_polynomial(const vector<N>& inputs, const vector<N>& results,
               const fit_options& options = {}) noexcept;
template <std::size_t Degree, std::size_t N>
[[nodiscard]] constexpr std::optional<polynomial_fit<Degree>>
fit_polynomial(const vector<N>& inputs, const vector<N>& results, const vector<N>& weights,
               const fit_options& options = {}) noexcept;

// fit_linear({readings, celsius}, grams): one list for each input.
template <std::size_t Inputs>
[[nodiscard]] constexpr std::optional<linear_fit<Inputs>>
fit_linear(const std::span<const double> (&inputs)[Inputs], std::span<const double> results,
           const fit_options& options = {}) noexcept;
template <std::size_t Inputs>
[[nodiscard]] constexpr std::optional<linear_fit<Inputs>>
fit_linear(const std::span<const double> (&inputs)[Inputs], std::span<const double> results,
           std::span<const double> weights, const fit_options& options = {}) noexcept;
template <std::size_t Inputs, std::size_t N>
[[nodiscard]] constexpr std::optional<linear_fit<Inputs>>
fit_linear(const vector<N> (&inputs)[Inputs], const vector<N>& results,
           const fit_options& options = {}) noexcept;
template <std::size_t Inputs, std::size_t N>
[[nodiscard]] constexpr std::optional<linear_fit<Inputs>>
fit_linear(const vector<N> (&inputs)[Inputs], const vector<N>& results, const vector<N>& weights,
           const fit_options& options = {}) noexcept;

} // namespace vtr::linalg

#include <vtr/linalg/detail/fit_impl.hpp> // IWYU pragma: export
