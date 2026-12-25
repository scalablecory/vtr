// The K-weighting of ITU-R BS.1770-6 (December 2026), Annex 1, for any sample rate: two
// filters that hear a sound as a head in front of a loudspeaker does, and the low-pass that
// Attachment 2 puts before them where the rate is above 48 kHz.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <utility>
#include <vtr/fmath/fmath.hpp>
#include <vtr/signal_filter/section.hpp>

namespace vtr::audio_meter::detail {
using section = signal_filter::section_coefficients;

// Tables 1 and 2 of the standard, for 48 kHz: what the head does, and the bass that is
// heard less.
inline constexpr double table_rate = 48000;
inline constexpr section table_head{.b0 = 1.53512485958697,
                                    .b1 = -2.69169618940638,
                                    .b2 = 1.19839281085285,
                                    .a1 = -1.69065929318241,
                                    .a2 = 0.73248077421585};
inline constexpr section table_bass{
    .b0 = 1, .b1 = -2, .b2 = 1, .a1 = -1.99004745483398, .a2 = 0.99007225036621};

// The square of a polynomial's size on the unit circle, |c0 + c1 z^-1 + c2 z^-2|^2, is
// `at_0 + first p + second p^2`, where p = sin^2(pi f / rate).
struct power_of {
  double at_0, first, second;
  constexpr power_of(double c0, double c1, double c2) noexcept
      : at_0((c0 + c1 + c2) * (c0 + c1 + c2)), first(-4 * (c0 * c1 + 4 * c0 * c2 + c1 * c2)),
        second(16 * c0 * c2) {}
  [[nodiscard]] constexpr double at(double p) const noexcept {
    return at_0 + p * (first + p * second);
  }
};
constexpr double place_of(double hz, double rate) noexcept {
  const double sine = fmath::sin(fmath::pi * hz / rate);
  return sine * sine;
}

// The polynomial whose power is 1 + first p + second p^2, with its zeros inside the circle.
constexpr std::array<double, 3> root_of(double first, double second) noexcept {
  const double end = fmath::sqrt(1 + first + second), sum = (1 + end) / 2;
  const double apart = fmath::sqrt(sum * sum - second / 4);
  return {(sum + apart) / 2, (1 - end) / 2, (sum - apart) / 2};
}

// The head's filter at another rate: as loud as the table's at four pitches, and at 0 Hz
// by its form, which are five conditions for five numbers. It stays within 0.014 dB of the
// table from 20 Hz to 0.499 of an 8 kHz rate, and within 0.0005 dB from 22,050 Hz up. The
// usual way, over the analog filter, is 0.2 dB off at 8 kHz.
constexpr section head_at(double rate) noexcept {
  constexpr power_of over(table_head.b0, table_head.b1, table_head.b2),
      under(1, table_head.a1, table_head.a2);
  const std::array hz{700.0, 1500.0, 2500.0, std::min(0.47 * rate, 20000.0)};
  // over'(p) - power * under'(p) = 0 at each, solved for the unknown halves of both.
  std::array<std::array<double, 5>, 4> rows{};
  for (std::size_t i = 0; i < rows.size(); ++i) {
    const double from = place_of(hz[i], table_rate), p = place_of(hz[i], rate);
    const double power = over.at(from) / under.at(from);
    rows[i] = {p, p * p, -power * p, -power * p * p, power - 1};
  }
  for (std::size_t i = 0; i < rows.size(); ++i) {
    std::size_t best = i;
    for (std::size_t row = i + 1; row < rows.size(); ++row)
      if (fmath::fabs(rows[row][i]) > fmath::fabs(rows[best][i]))
        best = row;
    std::swap(rows[i], rows[best]);
    for (std::size_t row = 0; row < rows.size(); ++row) {
      if (row == i)
        continue;
      const double times = rows[row][i] / rows[i][i];
      for (std::size_t k = i; k < 5; ++k)
        rows[row][k] -= times * rows[i][k];
    }
  }
  const auto value = [&](std::size_t i) { return rows[i][4] / rows[i][i]; };
  const auto b = root_of(value(0), value(1)), a = root_of(value(2), value(3));
  return {b[0] / a[0], b[1] / a[0], b[2] / a[0], a[1] / a[0], a[2] / a[0]};
}

// The bass filter at another rate: the bilinear transform of the table's, which keeps its
// corner at 38 Hz where it was. So far below every rate it is the same to 0.0001 dB.
constexpr section bass_at(double rate) noexcept {
  // The table with z^-1 = (1 - t) / (1 + t): 4 t^2 / (at_0 + at_1 t + at_2 t^2).
  constexpr double at_0 = 1 + table_bass.a1 + table_bass.a2, at_1 = 2 * (1 - table_bass.a2),
                   at_2 = 1 - table_bass.a1 + table_bass.a2;
  constexpr double corner = fmath::sqrt(at_0 / at_2); // tan(pi hz / 48000)
  constexpr double hz = 38.13547087611304;
  const double angle = fmath::pi * hz / rate;
  const double warp = corner * fmath::cos(angle) / fmath::sin(angle);
  const double one = at_1 * warp, two = at_2 * warp * warp, whole = at_0 + one + two;
  const double gain = 4 * warp * warp / whole;
  return {gain, -2 * gain, gain, 2 * (at_0 - two) / whole, (at_0 - one + two) / whole};
}

// How far the low-pass for rates above 48 kHz reaches to each side: 150 samples at 96 kHz,
// as in Table 6, and the same time at others. 0 where there is none.
constexpr std::size_t low_pass_half(double rate) noexcept {
  return rate > table_rate ? static_cast<std::size_t>(150 * rate / 96000 + 0.5) : 0;
}
// The sample `away` from the middle of that filter: a sinc that ends at 24 kHz under a
// Blackman-Harris window, which is Table 6 at 96 kHz.
constexpr double low_pass_tap(std::size_t away, std::size_t half, double rate) noexcept {
  const double x = static_cast<double>(away);
  const double turn = fmath::pi * x / static_cast<double>(half);
  const double window = 0.35875 + 0.48829 * fmath::cos(turn) + 0.14128 * fmath::cos(2 * turn) +
                        0.01168 * fmath::cos(3 * turn);
  const double ideal = away == 0 ? table_rate / rate
                                 : fmath::sin(fmath::pi * x * table_rate / rate) / (fmath::pi * x);
  return ideal * window;
}
} // namespace vtr::audio_meter::detail
