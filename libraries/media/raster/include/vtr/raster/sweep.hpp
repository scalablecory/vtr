// How much of each pixel a shape covers, column by column from the left. What becomes of a share is
// the caller's: to mix two colors by it as light is mixed gives a smooth edge
// (vtr/canvas/light.hpp), to mix their numbers a rough one.
//
//   const bool drawn = raster::each_pixel(line, [&](int x, int y, float share) { ... });
//
// A share is the area of the pixel that lies within the shape's edges, not a count of samples. For
// a chart's curves it was off by 1/1700 on average, and by 1/180 at most; by 1/40 where a line goes
// up steeply and turns (README.md, "How exact a share is", has what was measured, and how).
//
// No bound is promised for every shape. Where over 31 edges begin or end in a column, it is looked
// at in 32 places from left to right, in 16 with over 64 edges. The dense wave of a sound was then
// off by up to 1/16, and lines without order by up to 1/10; upright bars as fine as these places
// can be all of a pixel, or none.
//
// However many edges lie in a column, all of them count: one with n takes up to n log n steps for
// each of the slices into which it is cut, so a hostile shape can take seconds (README.md, "What a
// shape costs").
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/raster/detail/column.hpp>
#include <vtr/raster/shape.hpp>

namespace vtr::raster {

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
      : columns_(of.columns_), edges_(of.edges_),
        column_(of.rows_, of.edges_, of.inside_, of.height_), x_(std::max(begin, 0) - 1),
        width_(of.width_), any_(of.fits() && of.inside_.top < of.inside_.bottom) {
    if (!any_)
      return;
    std::ranges::fill(columns_, detail::no_edge);
    std::ranges::fill(of.rows_, 0.0f);
    const auto first = static_cast<float>(x_ + 1), last = static_cast<float>(width_);
    for (std::size_t i = of.wanted_; i-- > 0;) { // so that a list has them as they were put in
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
    if (x_ + 1 >= width_) {
      column_.wipe();
      return false;
    }
    ++x_;
    if (any_) {
      const int count = take();
      column_.take(x_, active_, count);
    }
    return true;
  }
  [[nodiscard]] int x() const noexcept { return x_; }
  [[nodiscard]] const touched& rows() const noexcept { return column_.rows(); }
  // How much of the pixel in this row is covered: 0 for none, 1 for all of it.
  [[nodiscard]] float share(int row) const noexcept {
    const touched& of = column_.rows();
    return row < of.first || row >= of.end         ? 0
           : row >= of.whole && row < of.whole_end ? 1
                                                   : column_.share(row);
  }

private:
  // Brings the list of the edges in this column up to date, and gives their number.
  int take() noexcept {
    const auto left = static_cast<float>(x_);
    int count = 0;
    std::int32_t* link = &active_;
    while (*link != detail::no_edge) {
      auto& each = edges_[static_cast<std::size_t>(*link)];
      if (each.to <= left) {
        *link = each.next;
      } else {
        link = &each.next;
        ++count;
      }
    }
    *link = columns_[static_cast<std::size_t>(x_)];
    for (std::int32_t i = *link; i != detail::no_edge; i = edges_[static_cast<std::size_t>(i)].next)
      ++count;
    return count;
  }

  std::span<std::int32_t> columns_; // for each column the first of the edges that begin there
  std::span<detail::edge> edges_;
  detail::column column_;
  int x_, width_;
  bool any_;                              // whether the shape has its memory, and its window rows
  std::int32_t active_ = detail::no_edge; // the first of the edges in this column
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
