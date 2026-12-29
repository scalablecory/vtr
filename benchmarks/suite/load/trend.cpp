#include "trend.hpp"
#include "report.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace load {
namespace {

// A slope of nothing gets over three of its errors once in some hundred runs. One that is so many
// errors over a limit gets over it in four runs of five.
constexpr double sure = 3;
constexpr double mostly = 0.84;
// The error is an estimate, and neighbours that are alike make it too small: of rises that are so
// many times as large, 4 of 5 are named also then (load_trend_test).
constexpr double to_be_sure = 1.5;

struct line {
  double slope = 0; // for a piece
  double error = 0;
  double begin = 0; // its value before the first piece that it was laid through
};

line line_through(std::span<const double> each) {
  const std::size_t size = each.size();
  std::vector<double> slopes;
  slopes.reserve(size * (size - 1) / 2);
  for (std::size_t i = 0; i < size; ++i)
    for (std::size_t j = i + 1; j < size; ++j)
      slopes.push_back((each[j] - each[i]) / static_cast<double>(j - i));
  std::ranges::sort(slopes);
  line out;
  out.slope = median(slopes);
  std::vector<double> rest(size);
  for (std::size_t i = 0; i < size; ++i)
    rest[i] = each[i] - out.slope * (static_cast<double>(i) + 0.5);
  out.begin = median(rest);
  double squares = 0;
  double neighbours = 0;
  for (std::size_t i = 0; i < size; ++i) {
    rest[i] -= out.begin;
    squares += rest[i] * rest[i];
    if (i != 0)
      neighbours += rest[i] * rest[i - 1];
  }
  const double alike = squares > 0 ? std::clamp(neighbours / squares, 0.0, 0.9) : 0;
  const auto n = static_cast<double>(size);
  const double half = std::sqrt(n * (n - 1) * (2 * n + 5) / 18 * (1 + alike) / (1 - alike)) / 2;
  const double middle = static_cast<double>(slopes.size()) / 2;
  const auto last = static_cast<double>(slopes.size() - 1);
  const auto low = static_cast<std::size_t>(std::max(0.0, middle - half));
  const auto high = static_cast<std::size_t>(std::min(last, middle + half));
  out.error = (slopes[high] - slopes[low]) / 2;
  return out;
}

std::span<const double> after_the_first_quarter(std::span<const double> each) {
  return each.subspan(each.size() / 4);
}

// In the last quarter, for good or since a moment ago.
std::optional<change> higher_at_the_end(std::span<const double> each, double by) {
  const std::size_t size = each.size() / 4;
  const auto second = each.subspan(each.size() - 3 * size, size);
  const auto last = each.last(size);
  const double before = median({second.begin(), second.end()});
  const double after = median({last.begin(), last.end()});
  if (after <= *std::ranges::max_element(second) || after <= before * (1 + by))
    return std::nullopt;
  return change{before, after, false};
}

// In the last pieces alone, too few to move the median of the last quarter.
std::optional<change> higher_since_a_moment(std::span<const double> looked_at, std::size_t pieces,
                                            double by) {
  const std::size_t few = std::max<std::size_t>(3, pieces / 10);
  const auto earlier = looked_at.first(looked_at.size() - few);
  const auto last = looked_at.last(few);
  const double before = median({earlier.begin(), earlier.end()});
  const double after = median({last.begin(), last.end()});
  if (*std::ranges::min_element(last) <= *std::ranges::max_element(earlier) ||
      after <= before * (1 + by))
    return std::nullopt;
  return change{before, after, false};
}

} // namespace

trend rose(std::span<const double> each, const allowed_rise& may) {
  trend out;
  if (each.size() < least_pieces)
    return out;
  const auto looked_at = after_the_first_quarter(each);
  const double usual = median({looked_at.begin(), looked_at.end()});
  if (usual <= 0)
    return out;
  const line its = line_through(looked_at);
  const auto pieces = static_cast<double>(each.size());
  const double risen = its.slope * pieces;
  const double error = its.error * pieces;
  const double least = std::max(may.steady * usual, sure * error);
  out.unseen = to_be_sure * (least + mostly * error) / usual;
  if (risen > least) {
    const double begin = its.begin - its.slope * static_cast<double>(each.size() / 4);
    out.up = change{begin, begin + risen};
  } else {
    out.up = higher_at_the_end(each, may.late);
    if (!out.up)
      out.late = higher_since_a_moment(looked_at, each.size(), may.late);
  }
  return out;
}

trend grows(std::span<const double> each, double least, double part) {
  trend out;
  if (each.size() < least_pieces)
    return out;
  constexpr std::size_t groups = 9;
  const auto looked_at = after_the_first_quarter(each);
  std::array<double, groups> lowest{};
  for (std::size_t i = 0; i < groups; ++i) {
    const std::size_t from = i * looked_at.size() / groups;
    const std::size_t to = (i + 1) * looked_at.size() / groups;
    lowest[i] = *std::ranges::min_element(looked_at.subspan(from, to - from));
  }
  const std::span<const double> all(lowest);
  const line its = line_through(all);
  constexpr double in_a_run = 12; // groups: the nine are three quarters
  const double grown = its.slope * in_a_run;
  const double error = its.error * in_a_run;
  const double small = std::max(least, part * median({all.begin(), all.end()}));
  const double enough = std::max(small, sure * error);
  out.unseen = to_be_sure * (enough + mostly * error);
  const double highest = *std::ranges::max_element(all.first(5));
  if (grown > enough) {
    const double early = line_through(all.first(5)).slope;
    const double late = line_through(all.last(5)).slope;
    const double before = its.begin - its.slope * 3;
    const change so_much{before, before + grown};
    if (early > 0.3 * its.slope && late > 0.3 * its.slope && 2 * late > early &&
        lowest.back() > highest)
      out.up = so_much;
    else if (early > late && late * in_a_run > small) {
      out.up = so_much;
      out.fades = true;
    }
  }
  if (!out.up && lowest.back() > highest + small)
    out.late = change{highest, lowest.back(), false};
  return out;
}

} // namespace load
