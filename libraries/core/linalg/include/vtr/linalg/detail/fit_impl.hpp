// The bodies of fit.hpp's functions, which includes this file at its end.
#pragma once

#include <vtr/linalg/fit.hpp> // IWYU pragma: keep

namespace vtr::linalg {

namespace detail {

using list = std::span<const double>;

constexpr bool misses_too_far(double typical_miss, const fit_options& options) noexcept {
  return options.typical_miss_below != fmath::inf && !(typical_miss < options.typical_miss_below);
}

// Gives every point to a fitter: add(fitter, i, weight) for number i, of weight weights[i], or
// 1 if there are no weights.
template <class Fitter, class Add>
constexpr auto fit_all(Fitter fitter, std::size_t points, const list* weights, Add add) noexcept {
  if (weights != nullptr && weights->size() != points)
    vtr::panic("linalg: a fit's lists have different lengths");
  for (std::size_t i = 0; i < points; ++i)
    add(fitter, i, weights != nullptr ? (*weights)[i] : 1.0);
  return fitter.fit();
}

// For the fitters with one input.
template <class Fitter>
constexpr auto fit_one(list inputs, list results, const list* weights,
                       const fit_options& options) noexcept {
  if (inputs.size() != results.size())
    vtr::panic("linalg: a fit's lists have different lengths");
  return fit_all(Fitter(options), results.size(), weights,
                 [&](Fitter& fitter, std::size_t i, double weight) {
                   fitter.add(inputs[i], results[i], weight);
                 });
}

template <std::size_t Inputs>
constexpr auto fit_several(const list (&inputs)[Inputs], list results, const list* weights,
                           const fit_options& options) noexcept {
  for (const list& input : inputs)
    if (input.size() != results.size())
      vtr::panic("linalg: a fit's lists have different lengths");
  using fitter_type = linear_fitter<Inputs>;
  return fit_all(fitter_type(options), results.size(), weights,
                 [&](fitter_type& fitter, std::size_t i, double weight) {
                   std::array<double, Inputs> point{};
                   for (std::size_t j = 0; j < Inputs; ++j)
                     point[j] = inputs[j][i];
                   fitter.add(point, results[i], weight);
                 });
}

template <std::size_t Inputs, std::size_t N>
constexpr auto fit_vectors(const vector<N> (&inputs)[Inputs], list results, const list* weights,
                           const fit_options& options) noexcept {
  list lists[Inputs];
  for (std::size_t j = 0; j < Inputs; ++j)
    lists[j] = inputs[j].a;
  return fit_several(lists, results, weights, options);
}

} // namespace detail

template <std::size_t Degree>
constexpr polynomial_fit<Degree>::polynomial_fit(double first_input, double first_result,
                                                 const detail::fitted<Degree>& answer) noexcept
    : first_input_(first_input), first_result_(first_result), miss_(answer.typical_miss) {
  factors_[0] = answer.offset;
  for (std::size_t k = 0; k < Degree; ++k)
    factors_[1 + k] = answer.factors[k];
}

template <std::size_t Degree>
constexpr double polynomial_fit<Degree>::coefficient(std::size_t power) const noexcept {
  if (power > Degree)
    vtr::panic("linalg: a fit has no coefficient for this power");
  // Horner's rule with (input - first_input_) multiplied out: `powers` are those of input.
  std::array<double, Degree + 1> powers{};
  for (std::size_t k = Degree + 1; k-- > 0;) {
    for (std::size_t j = Degree; j > 0; --j)
      powers[j] = powers[j - 1] - first_input_ * powers[j];
    powers[0] = factors_[k] - first_input_ * powers[0];
  }
  return power == 0 ? first_result_ + powers[0] : powers[power];
}

template <std::size_t Inputs>
constexpr double linear_fit<Inputs>::at(const std::array<double, Inputs>& inputs) const noexcept {
  double sum = offset_;
  for (std::size_t j = 0; j < Inputs; ++j)
    sum += factors_[j] * (inputs[j] - first_inputs_[j]);
  return first_result_ + sum;
}

constexpr void line_fitter::add(double input, double result, double weight) noexcept {
  if (!begun_ && weight != 0.0 && !options_.through_zero) {
    first_input_ = input;
    first_result_ = result;
    begun_ = true;
  }
  points_.add({input - first_input_}, result - first_result_, weight);
}

constexpr std::optional<line_fit> line_fitter::fit() const noexcept {
  const auto answer = points_.solve();
  if (!answer || detail::misses_too_far(answer->typical_miss, options_))
    return std::nullopt;
  return line_fit(first_input_, first_result_, *answer);
}

template <std::size_t Degree>
constexpr void polynomial_fitter<Degree>::add(double input, double result, double weight) noexcept {
  if (!begun_ && weight != 0.0 && !options_.through_zero) {
    first_input_ = input;
    first_result_ = result;
    begun_ = true;
  }
  std::array<double, Degree> powers{};
  double power = 1.0;
  for (double& value : powers)
    value = power *= input - first_input_;
  points_.add(powers, result - first_result_, weight);
}

template <std::size_t Degree>
constexpr std::optional<polynomial_fit<Degree>> polynomial_fitter<Degree>::fit() const noexcept {
  const auto answer = points_.solve();
  if (!answer || detail::misses_too_far(answer->typical_miss, options_))
    return std::nullopt;
  return polynomial_fit<Degree>(first_input_, first_result_, *answer);
}

template <std::size_t Inputs>
constexpr void linear_fitter<Inputs>::add(const std::array<double, Inputs>& inputs, double result,
                                          double weight) noexcept {
  if (!begun_ && weight != 0.0 && !options_.through_zero) {
    first_inputs_ = inputs;
    first_result_ = result;
    begun_ = true;
  }
  std::array<double, Inputs> from_first{};
  for (std::size_t j = 0; j < Inputs; ++j)
    from_first[j] = inputs[j] - first_inputs_[j];
  points_.add(from_first, result - first_result_, weight);
}

template <std::size_t Inputs>
constexpr std::optional<linear_fit<Inputs>> linear_fitter<Inputs>::fit() const noexcept {
  const auto answer = points_.solve();
  if (!answer || detail::misses_too_far(answer->typical_miss, options_))
    return std::nullopt;
  return linear_fit<Inputs>(first_inputs_, first_result_, *answer);
}

constexpr std::optional<line_fit> fit_line(std::span<const double> inputs,
                                           std::span<const double> results,
                                           const fit_options& options) noexcept {
  return detail::fit_one<line_fitter>(inputs, results, nullptr, options);
}
constexpr std::optional<line_fit> fit_line(std::span<const double> inputs,
                                           std::span<const double> results,
                                           std::span<const double> weights,
                                           const fit_options& options) noexcept {
  return detail::fit_one<line_fitter>(inputs, results, &weights, options);
}
template <std::size_t N>
constexpr std::optional<line_fit> fit_line(const vector<N>& inputs, const vector<N>& results,
                                           const fit_options& options) noexcept {
  return detail::fit_one<line_fitter>(inputs.a, results.a, nullptr, options);
}
template <std::size_t N>
constexpr std::optional<line_fit> fit_line(const vector<N>& inputs, const vector<N>& results,
                                           const vector<N>& weights,
                                           const fit_options& options) noexcept {
  const detail::list weight = weights.a;
  return detail::fit_one<line_fitter>(inputs.a, results.a, &weight, options);
}

template <std::size_t Degree>
constexpr std::optional<polynomial_fit<Degree>>
fit_polynomial(std::span<const double> inputs, std::span<const double> results,
               const fit_options& options) noexcept {
  return detail::fit_one<polynomial_fitter<Degree>>(inputs, results, nullptr, options);
}
template <std::size_t Degree>
constexpr std::optional<polynomial_fit<Degree>>
fit_polynomial(std::span<const double> inputs, std::span<const double> results,
               std::span<const double> weights, const fit_options& options) noexcept {
  return detail::fit_one<polynomial_fitter<Degree>>(inputs, results, &weights, options);
}
template <std::size_t Degree, std::size_t N>
constexpr std::optional<polynomial_fit<Degree>>
fit_polynomial(const vector<N>& inputs, const vector<N>& results,
               const fit_options& options) noexcept {
  return detail::fit_one<polynomial_fitter<Degree>>(inputs.a, results.a, nullptr, options);
}
template <std::size_t Degree, std::size_t N>
constexpr std::optional<polynomial_fit<Degree>>
fit_polynomial(const vector<N>& inputs, const vector<N>& results, const vector<N>& weights,
               const fit_options& options) noexcept {
  const detail::list weight = weights.a;
  return detail::fit_one<polynomial_fitter<Degree>>(inputs.a, results.a, &weight, options);
}

template <std::size_t Inputs>
constexpr std::optional<linear_fit<Inputs>>
fit_linear(const std::span<const double> (&inputs)[Inputs], std::span<const double> results,
           const fit_options& options) noexcept {
  return detail::fit_several(inputs, results, nullptr, options);
}
template <std::size_t Inputs>
constexpr std::optional<linear_fit<Inputs>>
fit_linear(const std::span<const double> (&inputs)[Inputs], std::span<const double> results,
           std::span<const double> weights, const fit_options& options) noexcept {
  return detail::fit_several(inputs, results, &weights, options);
}
template <std::size_t Inputs, std::size_t N>
constexpr std::optional<linear_fit<Inputs>> fit_linear(const vector<N> (&inputs)[Inputs],
                                                       const vector<N>& results,
                                                       const fit_options& options) noexcept {
  return detail::fit_vectors(inputs, results.a, nullptr, options);
}
template <std::size_t Inputs, std::size_t N>
constexpr std::optional<linear_fit<Inputs>>
fit_linear(const vector<N> (&inputs)[Inputs], const vector<N>& results, const vector<N>& weights,
           const fit_options& options) noexcept {
  const detail::list weight = weights.a;
  return detail::fit_vectors(inputs, results.a, &weight, options);
}

} // namespace vtr::linalg
