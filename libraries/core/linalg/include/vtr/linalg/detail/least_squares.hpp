// What every fit of fit.hpp rests on: measurements come one at a time, and a triangle keeps
// all that the answer needs of them.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vtr/fmath/sqrt.hpp>

namespace vtr::linalg::detail {

// The answer to y = offset + factors[0] * columns[0] + ..., counted from the first point.
template <std::size_t Columns>
struct fitted {
  std::array<double, Columns> factors{};
  double offset = 0.0;
  double typical_miss = 0.0; // infinite when no more points, or weight, than unknowns
};

// The upper triangle R of a QR factorization, with the right side as its last column. Each
// row is turned into it by rotations (Givens), so the condition number is not squared. No
// step squares a value of the caller's, so none is too large or too small for that.
template <std::size_t Columns>
class least_squares {
public:
  constexpr explicit least_squares(bool through_zero) noexcept : through_zero_(through_zero) {}

  // One point, of so much weight. After a NaN, an infinity or a weight below 0 there is no
  // answer any more. A weight of 0 changes nothing, whatever the point is.
  constexpr void add(const std::array<double, Columns>& columns, double y, double weight) noexcept {
    if (weight == 0.0)
      return;
    const double scale = weight > 0.0 ? fmath::sqrt(weight) : fmath::nan;
    weight_ += weight;
    count_ += count_ < size;
    std::array<double, size> row{};
    row[0] = through_zero_ ? 0.0 : scale;
    for (std::size_t j = 0; j < Columns; ++j)
      row[1 + j] = scale * columns[j];
    row[size - 1] = scale * y;
    for (const double value : row)
      finite_ = finite_ && fmath::isfinite(value);
    if (!finite_)
      return;
    for (std::size_t j = 0; j < size; ++j)
      turn(j, row);
  }

  // Nothing if the points do not determine the unknowns, or a value was not finite or became
  // too large.
  [[nodiscard]] constexpr std::optional<fitted<Columns>> solve() const noexcept {
    if (!finite_)
      return std::nullopt;
    const std::size_t first = through_zero_ ? 1 : 0;
    for (std::size_t j = first; j < size - 1; ++j)
      if (!determined(j))
        return std::nullopt;
    std::array<double, size> x{};
    for (std::size_t i = size - 1; i-- > first;) {
      double rest = r_[i][size - 1];
      for (std::size_t j = i + 1; j < size - 1; ++j)
        rest -= r_[i][j] * x[j];
      x[i] = rest / r_[i][i];
      if (!fmath::isfinite(x[i]))
        return std::nullopt;
    }
    fitted<Columns> answer;
    answer.offset = x[0];
    for (std::size_t j = 0; j < Columns; ++j)
      answer.factors[j] = x[1 + j];
    // Two points of weight 4 are met as exactly as two of weight 1.
    const std::size_t unknowns = size - 1 - first;
    const double spare = weight_ - static_cast<double>(unknowns);
    answer.typical_miss = count_ > unknowns && spare > 0.0
                              ? fmath::fabs(r_[size - 1][size - 1]) / fmath::sqrt(spare)
                              : fmath::inf;
    return answer;
  }

private:
  static constexpr std::size_t size = Columns + 2; // the offset, the columns, the right side

  // Turns the triangle's row j and `row` against each other until row[j] is 0.
  constexpr void turn(std::size_t j, std::array<double, size>& row) noexcept {
    const double a = r_[j][j], b = row[j];
    if (b == 0.0)
      return;
    // cosine and sine of the angle, by the larger of the two, so that no square overflows.
    double cosine = 0.0, sine = 0.0;
    if (fmath::fabs(a) > fmath::fabs(b)) {
      const double ratio = b / a;
      cosine = 1.0 / fmath::sqrt(1.0 + ratio * ratio);
      sine = cosine * ratio;
    } else {
      const double ratio = a / b;
      sine = 1.0 / fmath::sqrt(1.0 + ratio * ratio);
      cosine = sine * ratio;
    }
    for (std::size_t k = j; k < size; ++k) {
      const double above = r_[j][k];
      r_[j][k] = cosine * above + sine * row[k];
      row[k] = cosine * row[k] - sine * above;
      finite_ = finite_ && fmath::isfinite(r_[j][k]) && fmath::isfinite(row[k]);
    }
  }

  // Whether the columns before column j leave more of it than rounding: lstsq's rule.
  [[nodiscard]] constexpr bool determined(std::size_t j) const noexcept {
    constexpr double rounding = 1e-12;
    double largest = 0.0;
    for (std::size_t i = 0; i <= j; ++i)
      largest = fmath::fabs(r_[i][j]) > largest ? fmath::fabs(r_[i][j]) : largest;
    if (largest == 0.0)
      return false;
    double squares = 0.0; // of the column, in units of its largest value
    for (std::size_t i = 0; i <= j; ++i)
      squares += (r_[i][j] / largest) * (r_[i][j] / largest);
    return fmath::fabs(r_[j][j]) / largest > rounding * fmath::sqrt(squares);
  }

  std::array<std::array<double, size>, size> r_{};
  double weight_ = 0.0;     // of all points
  std::uint32_t count_ = 0; // of the points with a weight; stops at `size`
  bool finite_ = true;
  bool through_zero_;
};

} // namespace vtr::linalg::detail
