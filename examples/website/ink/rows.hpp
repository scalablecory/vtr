// Which rows of a column of a picture are worked out again: a few runs of them. A knob that is
// turned moves some lines far apart from each other, and what lies between them stays as it is.
#pragma once

#include <algorithm>
#include <cstdint>

namespace ink {

// Rows from `first` to before `end`; none when `end` is not above `first`. Each is below 1 << 15.
struct rows {
  std::int16_t first = 0, end = 0;

  constexpr rows() noexcept = default;
  constexpr rows(int from, int to) noexcept
      : first(static_cast<std::int16_t>(from)), end(static_cast<std::int16_t>(to)) {}
};

// Runs of rows, from the top down, that do not touch each other. When there would be more than
// `Most`, two of them become one, with the rows between them.
template <int Most>
class runs {
public:
  void add(rows more) noexcept {
    if (more.first >= more.end)
      return;
    int at = 0;
    while (at < count_ && run_[at].end < more.first)
      ++at;
    int past = at; // those from `at` on that it touches
    while (past < count_ && run_[past].first <= more.end)
      ++past;
    if (past > at) {
      run_[at] = {std::min(run_[at].first, more.first), std::max(run_[past - 1].end, more.end)};
      std::copy(run_ + past, run_ + count_, run_ + at + 1);
      count_ = static_cast<std::int16_t>(count_ - (past - at - 1));
    } else if (count_ < Most) {
      std::copy_backward(run_ + at, run_ + count_, run_ + count_ + 1);
      run_[at] = more;
      ++count_;
    } else if (at == Most ||
               (at > 0 && more.first - run_[at - 1].end < run_[at].first - more.end)) {
      run_[at - 1].end = more.end;
    } else {
      run_[at].first = more.first;
    }
  }
  [[nodiscard]] const rows* begin() const noexcept { return run_; }
  [[nodiscard]] const rows* end() const noexcept { return run_ + count_; }

private:
  rows run_[Most];
  std::int16_t count_ = 0;
};

} // namespace ink
