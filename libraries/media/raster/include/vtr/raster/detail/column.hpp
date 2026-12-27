// One column of a sweep (sweep.hpp): from the edges that go through it to the share of each pixel.
//
// The area below an edge is put into a sum for each row, with the sign of its side, so that the sum
// from the top down to a row is the share of its pixel. For that no other edge may cross between
// the shape's two sides. In most columns there are two, from the left to the right (`two_sides`),
// or some such pairs with nothing between them (`parts`). What is neither is cut into slices in
// which it is so (`slices`).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

#include <vtr/raster/shape.hpp>

namespace vtr::raster {

// The rows of a column that a shape touches: from `first` to before `end`. Those from `whole` to
// before `whole_end`, if there are any, it covers wholly.
struct touched {
  int first = 0, end = 0, whole = 0, whole_end = 0;
};

namespace detail {

// Works on one column after the other, in the shape's memory. The edges of the column are a list.
class column {
public:
  // `sums` has two more than the picture has rows, all 0.
  column(std::span<float> sums, std::span<edge> edges, const window& inside, int height) noexcept
      : sums_(sums), edges_(edges), inside_(inside), height_(height) {}

  // Works out the shares of the column `x`, whose edges are the list `first`, `count` of them. The
  // list can have another order then.
  void take(int x, std::int32_t& first, int count) noexcept {
    wipe();
    if (count == 0)
      return;
    low_ = whole_end_ = static_cast<int>(sums_.size());
    filled_ = true;
    if (count > many)
      slices(x, first, count);
    else if (count > most_of_two || !two_sides(x, first))
      parts(x, first, count);
    if (!filled_ || whole_ >= whole_end_)
      whole_ = whole_end_ = high_ + 1;
    if (low_ <= high_)
      add_up();
    else
      low_ = whole_ = whole_end_ = 0; // for `wipe`
  }
  // Leaves the sums as they were.
  void wipe() noexcept {
    clear(low_, whole_);
    clear(whole_end_, high_ + 1);
    low_ = whole_ = whole_end_ = 0;
    high_ = -1;
    rows_ = {};
  }
  [[nodiscard]] const touched& rows() const noexcept { return rows_; }
  // Of a row that is touched and not wholly covered.
  [[nodiscard]] float share(int row) const noexcept { return sums_[static_cast<std::size_t>(row)]; }

private:
  static constexpr int most_of_two = 12; // edges in a column that can be two sides
  static constexpr int most_beside = 32; // edges in a slice that are put in order beside the list
  static constexpr int many = 64; // edges in a column, above which it is only cut, and into fewer
  static constexpr int most_slices = 32;     // but for those that end where edges cross
  static constexpr float hair = 1.0f / 1024; // nobody sees what is nowhere higher than this

  [[nodiscard]] edge& at(std::int32_t i) const noexcept {
    return edges_[static_cast<std::size_t>(i)];
  }
  static float height_at(const edge& each, float across) noexcept {
    return each.high + (across - each.from) * each.slope;
  }
  void clear(int first, int end) noexcept {
    for (int y = first; y < end; ++y)
      sums_[static_cast<std::size_t>(y)] = 0;
  }

  // Makes shares of the sums, but for the rows that are covered wholly.
  void add_up() noexcept {
    float sum = 0;
    const auto over = [&](int first, int end) {
      for (int y = first; y < end; ++y) {
        sum += sums_[static_cast<std::size_t>(y)];
        // What rounding leaves is nothing, or all.
        sums_[static_cast<std::size_t>(y)] = sum > 0.999f ? 1 : sum >= 0.001f ? sum : 0;
      }
    };
    over(low_, whole_);
    over(whole_end_, high_ + 1);
    rows_ = {low_, std::min(high_ + 1, height_), std::min(whole_, height_),
             std::min(whole_end_, height_)};
  }

  // One of two sides: how far it goes to the right, and between which places.
  struct side {
    float reached, top, bottom;
  };
  // Adds what is between two sides, each of one edge or of some that go on from each other to the
  // right, that do not cross. False, with nothing done, when the list is something else. It has at
  // most `most_of_two` edges.
  bool two_sides(int x, std::int32_t first) noexcept {
    const auto left = static_cast<float>(x), right = left + 1;
    if (left < inside_.left || right > inside_.right)
      return false;
    struct {
      float begins, ends, wide; // `wide` with the turn of the edge as its sign
    } found[most_of_two];
    int count = 0;
    constexpr float far = 1e30f;
    side one{left, far, -far}, other = one; // by the turn of their edges
    for (std::int32_t i = first; i != no_edge; i = at(i).next) {
      const edge& each = at(i);
      const float from = std::max(each.from, left), to = std::min(each.to, right);
      side& its = each.turn > 0 ? one : other;
      if (its.reached != from)
        return false;
      const float begins = height_at(each, from), ends = height_at(each, to);
      its = {to, std::min({its.top, begins, ends}), std::max({its.bottom, begins, ends})};
      found[count++] = {begins, ends, each.turn > 0 ? to - from : from - to};
    }
    if (one.reached != right || other.reached != right)
      return false;
    const bool above = one.top < other.top;
    const side &upper = above ? one : other, &lower = above ? other : one;
    if (!(upper.bottom <= lower.top)) // true when one lies on the other: nothing is between them
      return std::max(upper.bottom, lower.bottom) - upper.top < hair;
    for (int i = 0; i < count; ++i)
      put(found[i].begins, found[i].ends, above ? found[i].wide : -found[i].wide);
    reach(upper.top, upper.bottom, 1);
    reach(lower.top, lower.bottom, -1);
    return true;
  }

  // Whether nothing is open below these edges: at each place from the left of the column to its
  // right they turn as often one way as the other. That changes only where one begins or ends.
  [[nodiscard]] bool closed(float left, std::int32_t part) const noexcept {
    const auto turns = [&](float place) {
      int sum = 0;
      for (std::int32_t i = part; i != no_edge; i = at(i).next)
        if (at(i).from <= place && place < at(i).to)
          sum += at(i).turn;
      return sum;
    };
    for (std::int32_t i = part; i != no_edge; i = at(i).next)
      if (turns(std::max(at(i).from, left)) != 0 || (at(i).to < left + 1 && turns(at(i).to) != 0))
        return false;
    return true;
  }

  // Takes a column of at most `many` edges apart where nothing lies between what is above and what
  // is below, as between the lines of a chart, and adds each part by itself.
  void parts(int x, std::int32_t& first, int count) noexcept {
    const auto left = static_cast<float>(x), right = left + 1;
    struct {
      float top;
      std::int32_t edge;
    } order[many];
    count = 0;
    for (std::int32_t i = first; i != no_edge; i = at(i).next) {
      const edge& each = at(i);
      const float top = std::min(height_at(each, std::max(each.from, left)),
                                 height_at(each, std::min(each.to, right)));
      int place = count++;
      for (; place > 0 && order[place - 1].top > top; --place)
        order[place] = order[place - 1];
      order[place] = {top, i};
    }
    std::int32_t* link = &first;
    for (int i = 0; i < count;) {
      const int begin = i;
      std::int32_t part = no_edge;
      float bottom = inside_.top;
      float turns = 0; // the widths of the edges, by their turns: if it is not 0, one is open
      bool done = false, more = true;
      while (more) {
        edge& each = at(order[i].edge);
        const float from = std::max(each.from, left), to = std::min(each.to, right);
        bottom = std::max({bottom, height_at(each, from), height_at(each, to)});
        turns += each.turn > 0 ? to - from : from - to;
        std::int32_t* before = &part; // from left to right, as `two_sides` takes them
        while (i - begin < most_of_two && *before != no_edge && at(*before).from < each.from)
          before = &at(*before).next;
        each.next = *before;
        *before = order[i].edge;
        if (++i < count && (order[i].top < bottom || turns > hair || turns < -hair))
          continue;
        done = i - begin <= most_of_two && two_sides(x, part); // then nothing is open
        more = i < count && !done && !closed(left, part);
      }
      // By their heights again, so that a slice and the next column have little to put in order.
      std::int32_t& those = *link;
      for (int k = begin; k < i; ++k) {
        *link = order[k].edge;
        link = &at(order[k].edge).next;
      }
      *link = no_edge;
      if (!done)
        slices(x, those, i - begin);
      while (*link != no_edge) // in another order, `link` need not be the last
        link = &at(*link).next;
    }
  }

  // Cuts the column where edges begin or end, or into slices of one width if there would be more
  // than `most_slices`, and up to half as often again where edges cross; adds the areas of each.
  void slices(int x, std::int32_t& first, int edges) noexcept {
    // Each slice goes through all edges. Fewer than these show in the dense picture of a sound.
    const int even = edges <= many ? most_slices : most_slices / 2;
    const float left = std::max(static_cast<float>(x), inside_.left);
    const float right = std::min(static_cast<float>(x) + 1, inside_.right);
    filled_ = right - left == 1;
    if (!(left < right))
      return;
    float cuts[most_slices + most_slices / 2]; // those to come, the next one last
    int count = 1;
    int crossings = most_slices / 2;
    if (!where_edges_end(first, left, right, cuts, count)) {
      for (count = 0; count < even; ++count)
        cuts[count] = right - (right - left) * static_cast<float>(count) / static_cast<float>(even);
      crossings = 0;
    }
    for (float from = left; count > 0;) {
      const float to = cuts[count - 1];
      const float cross = slice(first, from, to, crossings > 0);
      if (cross != from) {
        cuts[count++] = cross;
        --crossings;
      } else {
        from = to;
        --count;
      }
    }
  }
  // The places from `right` down to `left` at which slices end: where an edge begins or ends. False
  // when these are more than `most_slices`.
  bool where_edges_end(std::int32_t first, float left, float right, float* cuts,
                       int& out_count) const noexcept {
    int count = 1;
    cuts[0] = right;
    for (std::int32_t i = first; i != no_edge; i = at(i).next)
      for (const float each : {at(i).from, at(i).to}) {
        if (each <= left || each >= right)
          continue;
        int place = count;
        while (cuts[place - 1] < each)
          --place;
        if (cuts[place - 1] == each)
          continue;
        if (count == most_slices)
          return false;
        std::copy_backward(cuts + place, cuts + count, cuts + count + 1);
        cuts[place] = each;
        ++count;
      }
    out_count = count;
    return true;
  }

  struct crossing { // of an edge with a slice: y in its middle, and at both ends
    float down, begins, ends;
    std::int32_t turn;
  };
  // An edge that ends within the slice, as it can where there are too many, goes on level.
  static crossing cross(const edge& each, float from, float to) noexcept {
    return {height_at(each, (from + to) / 2), height_at(each, std::max(from, each.from)),
            height_at(each, std::min(to, each.to)), each.turn};
  }
  // Goes down a slice: inside is where the edges above turn more one way.
  struct descent {
    crossing from{};
    std::int32_t turns = 0;
    bool any = false; // whether something was inside
  };
  void pass(descent& down, const crossing& one, float wide) noexcept {
    if (down.turns == 0)
      down.from = one;
    down.turns += one.turn;
    if (down.turns != 0 || !(down.from.down < one.down))
      return;
    const auto edge = [&](const crossing& each, float inside) {
      reach(std::min(each.begins, each.ends), std::max(each.begins, each.ends), inside);
      put(each.begins, each.ends, inside * wide);
    };
    edge(down.from, 1);
    edge(one, -1);
    down.any = true;
  }

  // Adds the parts of a slice that are inside, and gives `from`. When two edges cross between its
  // ends and `may_cut`, adds nothing and gives the place, which is another one: a crossing that
  // rounds to an end needs no cut.
  float slice(std::int32_t& first, float from, float to, bool may_cut) noexcept {
    const float middle = (from + to) / 2;
    crossing found[most_beside];
    int count = 0;
    for (std::int32_t i = first; i != no_edge; i = at(i).next) {
      const auto& each = at(i);
      if (middle < each.from || middle >= each.to)
        continue;
      if (count == most_beside) {
        crowded_slice(first, from, to);
        return from;
      }
      const auto one = cross(each, from, to);
      int place = count++;
      for (; place > 0 && found[place - 1].down > one.down; --place)
        found[place] = found[place - 1];
      found[place] = one;
    }
    for (int i = 0; i + 1 < count && may_cut; ++i)
      if (const float cut = from + (to - from) * crossed(found[i], found[i + 1]);
          cut > from && cut < to)
        return cut;
    descent down;
    for (int i = 0; i < count; ++i)
      pass(down, found[i], to - from);
    filled_ = filled_ && down.any;
    return from;
  }
  // Which part of the slice is before the place where an edge crosses the one below it; else 0.
  static constexpr float crossed(const crossing& one, const crossing& below) noexcept {
    const float begins = below.begins - one.begins, ends = below.ends - one.ends;
    return begins < -hair || ends < -hair ? begins / (begins - ends) : 0;
  }
  // A slice with any number of edges: the list itself is put in order.
  void crowded_slice(std::int32_t& first, float from, float to) noexcept {
    const float middle = (from + to) / 2;
    sort(first, middle);
    descent down;
    for (std::int32_t i = first; i != no_edge; i = at(i).next)
      if (const auto& each = at(i); middle >= each.from && middle < each.to)
        pass(down, cross(each, from, to), to - from);
    filled_ = filled_ && down.any;
  }
  // Sorts the list by the heights at `middle`: merges each two parts that are in order already,
  // until the whole is. From one slice to the next few edges change their places.
  void sort(std::int32_t& first, float middle) noexcept {
    // Half as many parts are left each time, but not with heights that are no numbers.
    for (int times = 0; times < 32; ++times) {
      std::int32_t rest = first;
      std::int32_t* link = &first;
      int merges = 0;
      while (rest != no_edge) {
        ++merges;
        std::int32_t one = rest, other = cut_where_falling(one, middle);
        if (other == no_edge) {
          *link = one;
          break;
        }
        rest = cut_where_falling(other, middle);
        while (one != no_edge && other != no_edge) {
          std::int32_t& lower =
              height_at(at(other), middle) < height_at(at(one), middle) ? other : one;
          *link = lower;
          link = &at(lower).next;
          lower = *link;
        }
        *link = one != no_edge ? one : other;
        while (*link != no_edge)
          link = &at(*link).next;
      }
      if (merges <= 1)
        return;
    }
  }
  // Ends the list where the heights at `middle` begin to fall, and gives the rest of it.
  std::int32_t cut_where_falling(std::int32_t list, float middle) noexcept {
    float height = height_at(at(list), middle);
    for (std::int32_t next = at(list).next; next != no_edge; next = at(next).next) {
      const float down = height_at(at(next), middle);
      if (down < height)
        return std::exchange(at(list).next, no_edge);
      height = down;
      list = next;
    }
    return no_edge;
  }

  // Every row is made of what this gives. No edge has a height that is no number; for one, and in
  // `put` and `add_up` too, the picture is wrong, and nothing beyond the memory is written.
  [[nodiscard]] float within(float y) const noexcept {
    return y > inside_.top ? y < inside_.bottom ? y : inside_.bottom : inside_.top;
  }
  [[nodiscard]] int row_of(float y) const noexcept { return static_cast<int>(within(y)); }
  // The shape begins (`inside` 1), or ends (-1), between these places.
  void reach(float top, float bottom, float inside) noexcept {
    const int first = row_of(top), last = row_of(bottom) + 1;
    low_ = std::min(low_, first);
    high_ = std::max(high_, last);
    if (inside > 0)
      whole_ = std::max(whole_, last + 1);
    else
      whole_end_ = std::min(whole_end_, first);
  }
  // Puts a piece of an edge into the sums: what is below it has `more` inside. What is beyond the
  // window lies on its side.
  void put(float begins, float ends, float more) noexcept {
    float top = std::min(begins, ends), bottom = std::max(begins, ends);
    if (!(top >= inside_.top && bottom <= inside_.bottom)) {
      if (within(top) == within(bottom)) {
        put_level(row_of(top), within(top), more);
        return;
      }
      const float all = bottom - top;
      if (top < inside_.top)
        put_level(row_of(top), inside_.top, more * ((inside_.top - top) / all));
      if (bottom > inside_.bottom)
        put_level(row_of(bottom), inside_.bottom, more * ((bottom - inside_.bottom) / all));
      top = within(top);
      bottom = within(bottom);
      more *= (bottom - top) / all;
    }
    int row = static_cast<int>(top);
    const int last = static_cast<int>(bottom);
    if (row == last) {
      put_level(row, (top + bottom) / 2, more);
      return;
    }
    const float a_row = more / (bottom - top); // for one that it goes through from top to bottom
    const float above = static_cast<float>(row) + 1 - top;
    put_level(row, top + above / 2, a_row * above);
    while (++row < last)
      put_level(row, static_cast<float>(row) + 0.5f, a_row);
    const float rest = bottom - static_cast<float>(last);
    put_level(last, static_cast<float>(last) + rest / 2, a_row * rest);
  }
  void put_level(int row, float y, float more) noexcept {
    const float part = y - static_cast<float>(row);
    sums_[static_cast<std::size_t>(row)] += more * (1 - part);
    sums_[static_cast<std::size_t>(row) + 1] += more * part;
  }

  std::span<float> sums_; // all 0 but in this column
  std::span<edge> edges_;
  window inside_;
  int height_;
  touched rows_;
  // The first and the last row that something was put into; and those that lie wholly inside when
  // each slice has something inside, which `filled_` says. With a gap between two parts of a slice,
  // or of the column, there are none: `whole_end_` is then not above `whole_`.
  int low_ = 0, high_ = -1;
  int whole_ = 0, whole_end_ = 0;
  bool filled_ = false;
};

} // namespace detail
} // namespace vtr::raster
