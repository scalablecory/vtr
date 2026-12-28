// A sound at places between its samples, for a clock that is not its own. It knows nothing of the
// measuring kit, so that it can become a library, or a way into `signal-resample`.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <span>
#include <vector>

namespace kit {
// A sinc under a Kaiser window, 32 samples to each side. Before the first sample and after the
// last there is silence.
class between {
public:
  static constexpr int reach = 32, fine = 2048;
  between() : table_(reach * fine + 2) {
    constexpr double half_turn = std::numbers::pi;
    const auto bessel = [](double x) {
      double sum = 1, term = 1;
      for (int k = 1; k < 60; ++k)
        sum += term *= (x / (2 * k)) * (x / (2 * k));
      return sum;
    };
    for (std::size_t i = 0; i < table_.size(); ++i) {
      const double x = static_cast<double>(i) / fine, u = std::min(1., x / reach);
      table_[i] = (i == 0 ? 1 : std::sin(half_turn * x) / (half_turn * x)) *
                  bessel(12 * std::sqrt(1 - u * u)) / bessel(12);
    }
  }
  [[nodiscard]] double at(std::span<const double> x, double place) const {
    const auto base = static_cast<std::ptrdiff_t>(std::floor(place));
    const auto first = std::max<std::ptrdiff_t>(0, base - reach + 1);
    const auto last = std::min(base + reach, static_cast<std::ptrdiff_t>(x.size()) - 1);
    double sum = 0;
    for (std::ptrdiff_t i = first; i <= last; ++i) {
      const double far = std::fabs(place - static_cast<double>(i)) * fine;
      const auto cell = static_cast<std::size_t>(far);
      const double part = far - static_cast<double>(cell);
      sum += x[static_cast<std::size_t>(i)] *
             (table_[cell] + part * (table_[std::min(cell + 1, table_.size() - 1)] - table_[cell]));
    }
    return sum;
  }

private:
  std::vector<double> table_;
};

// The same sound at another rate. What the lower rate cannot hold must not be in it: the kit's
// signals end at 22 kHz.
inline std::vector<double> at_rate(std::span<const double> x, double from, double to) {
  static const between reader;
  std::vector<double> out(static_cast<std::size_t>(static_cast<double>(x.size()) * to / from));
  for (std::size_t i = 0; i < out.size(); ++i)
    out[i] = reader.at(x, static_cast<double>(i) * from / to);
  return out;
}
} // namespace kit
