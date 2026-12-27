// How much of each pixel a shape covers, column by column from the left. What becomes of a share is
// the caller's: to mix two colors by it as light is mixed gives a smooth edge
// (vtr/canvas/light.hpp), to mix their numbers a rough one.
//
//   const bool drawn = raster::each_pixel(line, [&](int x, int y, float share) { ... });
//
// A column is cut into upright slices, and the edges in the middle of each say what is inside. Each
// of them then has the area under it, of any slope, not a count of samples: a pixel's share is off
// by less than 1/500 beside a smooth curve. It is off by more where edges cross or end within a
// slice; beside a line that stands upright, by up to 1/32, and at a flat end or the side of an area
// that does, by up to 1/8; and where an edge leaves the window at its top or bottom, by up to 1/25.
//
// However many edges lie in a slice, all of them count: a slice of n takes about n log n steps.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/raster/shape.hpp>

namespace vtr::raster {

// The rows of a column that a shape touches: from `first` to before `end`. Those from `whole` to
// before `whole_end`, if there are any, it covers wholly.
struct touched {
  int first = 0, end = 0, whole = 0, whole_end = 0;
};

// Goes over the columns of a shape's picture. It works in the shape's memory, so there is one at a
// time for a shape, and nothing is put into the shape meanwhile.
//
//   for (raster::sweep column(line); column.next();)
//     for (int y = column.rows().first; y < column.rows().end; ++y)
//       use(column.x(), y, column.share(y));
//
// The columns of a shape that does not fit its memory have nothing.
class sweep {
public:
  // The first call of `next` goes to the column `begin`.
  explicit sweep(shape& of, int begin = 0) noexcept
      : columns_(of.columns_), sums_(of.rows_), edges_(of.edges_), inside_(of.inside_),
        x_(std::max(begin, 0) - 1), width_(of.width_), height_(of.height_), fits_(of.fits()) {
    if (!fits_)
      return;
    std::ranges::fill(columns_, detail::no_edge);
    std::ranges::fill(sums_, 0.0f);
    const auto first = static_cast<float>(x_ + 1), last = static_cast<float>(width_);
    for (std::size_t i = 0; i < of.wanted_; ++i) {
      auto& each = edges_[i];
      if (each.to <= first || each.from >= last)
        continue;
      auto& head = columns_[static_cast<std::size_t>(std::max(each.from, first))];
      each.next = head;
      head = static_cast<std::int32_t>(i);
    }
  }

  // Goes to the next column; false when there is none.
  bool next() noexcept {
    wipe();
    if (x_ + 1 >= width_)
      return false;
    ++x_;
    if (fits_ && slices())
      add_up();
    return true;
  }
  [[nodiscard]] int x() const noexcept { return x_; }
  [[nodiscard]] const touched& rows() const noexcept { return rows_; }
  // How much of the pixel in this row is covered: 0 for none, 1 for all of it.
  [[nodiscard]] float share(int row) const noexcept {
    return row < rows_.first || row >= rows_.end         ? 0
           : row >= rows_.whole && row < rows_.whole_end ? 1
                                                         : sums_[static_cast<std::size_t>(row)];
  }

private:
  friend struct sweep_parts;
  static constexpr std::int32_t none = detail::no_edge;
  // The slices of a column, and of one with an edge steeper than `steep`.
  static constexpr int coarse = 4, fine = 16;
  static constexpr float steep = 8;
  static constexpr int usual = 32; // edges in a slice that are put in order beside the list

  // Puts the edges of the column's slices into the sums. False when it has nothing inside.
  bool slices() noexcept {
    take();
    low_ = static_cast<int>(sums_.size());
    high_ = -1;
    whole_ = 0;
    whole_end_ = low_;
    single_ = true;
    if (active_ == none)
      return false;
    const auto left = static_cast<float>(x_);
    const int count = left < steep_until_ ? fine : coarse;
    wide_ = 1 / static_cast<float>(count);
    for (int k = 0; k < count; ++k)
      slice(left + (static_cast<float>(k) + 0.5f) * wide_);
    if (!single_ || whole_ >= whole_end_)
      whole_ = whole_end_ = high_ + 1;
    return high_ >= low_;
  }
  // Makes shares of the sums, but for the rows that are covered wholly.
  void add_up() noexcept {
    float sum = 0;
    const auto over = [&](int first, int end) {
      for (int y = first; y < end; ++y) {
        sum += sums_[static_cast<std::size_t>(y)];
        // What rounding leaves is nothing, or all.
        sums_[static_cast<std::size_t>(y)] = sum < 0.001f ? 0 : sum > 0.999f ? 1 : sum;
      }
    };
    over(low_, whole_);
    over(whole_end_, high_ + 1);
    rows_ = {low_, std::min(high_ + 1, height_), std::min(whole_, height_),
             std::min(whole_end_, height_)};
  }
  void wipe() noexcept {
    for (int y = low_; y < whole_; ++y)
      sums_[static_cast<std::size_t>(y)] = 0;
    for (int y = whole_end_; y <= high_; ++y)
      sums_[static_cast<std::size_t>(y)] = 0;
    low_ = whole_ = whole_end_ = 0;
    high_ = -1;
    rows_ = {};
  }

  // Brings the list of the edges in this column up to date.
  void take() noexcept {
    const auto left = static_cast<float>(x_);
    std::int32_t* link = &active_;
    while (*link != none) {
      auto& each = at(*link);
      if (each.to <= left)
        *link = each.next;
      else
        link = &each.next;
    }
    *link = columns_[static_cast<std::size_t>(x_)];
    for (std::int32_t i = *link; i != none; i = at(i).next)
      if (const auto& each = at(i); each.slope > steep || each.slope < -steep)
        steep_until_ = std::max(steep_until_, each.to);
  }
  [[nodiscard]] detail::edge& at(std::int32_t i) const noexcept {
    return edges_[static_cast<std::size_t>(i)];
  }

  struct crossing { // of an edge with the middle of a slice
    float down, slope;
    std::int32_t turn;
  };
  // Goes down a slice: inside is where the edges above turn more one way.
  struct descent {
    crossing from{};
    std::int32_t turns = 0;
    int spans = 0;
  };
  void pass(descent& down, const crossing& one) noexcept {
    if (down.turns == 0)
      down.from = one;
    down.turns += one.turn;
    if (down.turns == 0)
      down.spans += span(down.from, one);
  }
  static float height_at(const detail::edge& each, float middle) noexcept {
    return each.high + (middle - each.from) * each.slope;
  }

  // Adds the parts of a slice that are inside.
  void slice(float middle) noexcept {
    if (middle < inside_.left || middle > inside_.right) {
      single_ = false;
      return;
    }
    crossing found[usual];
    int count = 0;
    for (std::int32_t i = active_; i != none; i = at(i).next) {
      const auto& each = at(i);
      if (middle < each.from || middle >= each.to)
        continue;
      if (count == usual) {
        crowded_slice(middle);
        return;
      }
      const crossing one{height_at(each, middle), each.slope, each.turn};
      int place = count++;
      for (; place > 0 && found[place - 1].down > one.down; --place)
        found[place] = found[place - 1];
      found[place] = one;
    }
    descent down;
    for (int i = 0; i < count; ++i)
      pass(down, found[i]);
    single_ = single_ && down.spans == 1;
  }
  // The same for one with any number of edges: the list itself is put in order.
  void crowded_slice(float middle) noexcept {
    sort(middle);
    descent down;
    for (std::int32_t i = active_; i != none; i = at(i).next)
      if (const auto& each = at(i); middle >= each.from && middle < each.to)
        pass(down, {height_at(each, middle), each.slope, each.turn});
    single_ = single_ && down.spans == 1;
  }
  // Sorts the list by the heights at `middle`, merging runs of 1, 2, 4 and so on.
  void sort(float middle) noexcept {
    for (std::size_t size = 1;; size *= 2) {
      std::int32_t rest = active_;
      std::int32_t* link = &active_;
      int merges = 0;
      while (rest != none) {
        ++merges;
        std::int32_t one = rest, other = cut(one, size);
        rest = cut(other, size);
        while (one != none && other != none) {
          std::int32_t& lower =
              height_at(at(other), middle) < height_at(at(one), middle) ? other : one;
          *link = lower;
          link = &at(lower).next;
          lower = *link;
        }
        *link = one != none ? one : other;
        while (*link != none)
          link = &at(*link).next;
      }
      if (merges <= 1)
        return;
    }
  }
  // Ends a list after `size` edges, and gives the rest of it.
  std::int32_t cut(std::int32_t list, std::size_t size) noexcept {
    for (; list != none; list = at(list).next)
      if (--size == 0)
        return std::exchange(at(list).next, none);
    return none;
  }

  bool span(const crossing& from, const crossing& to) noexcept {
    if (!(std::max(from.down, inside_.top) < std::min(to.down, inside_.bottom)))
      return false;
    const auto [top, below_top] = put(from, 1);
    const auto [bottom, below_bottom] = put(to, -1);
    low_ = std::min({low_, top, bottom});
    high_ = std::max({high_, below_top, below_bottom});
    whole_ = std::max(whole_, below_top + 1);
    whole_end_ = std::min(whole_end_, bottom);
    return true;
  }
  struct reached { // rows of the sums
    int first, last;
  };
  // An edge in a slice: what is below it has a slice more, or less. The sum over the rows above a
  // row then gives its share.
  reached put(const crossing& edge, float sign) noexcept {
    // A steep one can be shorter than the slice, and counts as level in one of the fine ones.
    const float slope = edge.slope < 0 ? -edge.slope : edge.slope;
    const float half = slope > steep ? 0 : slope * wide_ / 2;
    const float y = std::clamp(edge.down, inside_.top, inside_.bottom);
    const float top = y - half, end = y + half;
    const int first = static_cast<int>(top), last = static_cast<int>(end);
    if (first == last || top < inside_.top || end > inside_.bottom) {
      const int row = static_cast<int>(y);
      put_level(row, y, sign * wide_);
      return {row, row + 1};
    }
    // It goes through more than one row: each has its part of the slice.
    float above = top;
    for (int row = first; row <= last; ++row) {
      const float below = std::min(end, static_cast<float>(row) + 1);
      put_level(row, (above + below) / 2, sign * wide_ * (below - above) / (end - top));
      above = below;
    }
    return {first, last + 1};
  }
  void put_level(int row, float y, float more) noexcept {
    const float part = y - static_cast<float>(row);
    sums_[static_cast<std::size_t>(row)] += more * (1 - part);
    sums_[static_cast<std::size_t>(row) + 1] += more * part;
  }

  std::span<std::int32_t> columns_; // for each column the first of the edges that begin there
  std::span<float> sums_;           // all 0 but in this column
  std::span<detail::edge> edges_;
  window inside_;
  int x_, width_, height_;
  bool fits_;
  std::int32_t active_ = none; // the first of the edges in this column
  touched rows_;
  // Of the column: the first and the last row that something was put into, and those that lie
  // wholly inside, if each slice had one part inside, which `single_` says.
  int low_ = 0, high_ = -1;
  int whole_ = 0, whole_end_ = 0;
  bool single_ = false;
  float wide_ = 0;        // a slice
  float steep_until_ = 0; // where the last steep edge ends
};

// Calls paint(x, y, share) for each pixel that the shape covers a part of, column by column. False
// when the shape does not fit its memory: then there is no call.
template <class Paint>
[[nodiscard]] bool each_pixel(shape& of, Paint&& paint) {
  if (!of.fits())
    return false;
  for (sweep column(of); column.next();)
    for (int y = column.rows().first; y < column.rows().end; ++y)
      if (const float share = column.share(y); share > 0)
        paint(column.x(), y, share);
  return true;
}

} // namespace vtr::raster
