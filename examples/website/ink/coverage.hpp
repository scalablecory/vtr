// How much of each pixel a shape covers: strokes of a width along smooth curves, dashed ones, and
// the area between two curves. What the shape covers twice counts once, so lines of one shape that
// cross or lie on each other are no darker there.
//
// A shape is a list of edges. A column of pixels is cut into upright slices, and the edges in the
// middle of each say what is inside. Each of them then has the area under it, of any slope, not a
// count of samples: a pixel's coverage is off by less than 1/500 beside a smooth curve. Where edges
// cross or end within a slice it is off by more, and an edge that stands upright, the end of a
// dash, is placed to 1/32 of a pixel.
//
// Places are in pixels from the top left, a pixel's middle at its index plus one half. No
// allocation: the memory is the caller's.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

#include <vtr/fmath/fmath.hpp>
#include <vtr/fmath/sqrt.hpp>

namespace ink {

struct place {
  float across = 0, down = 0;
};

// The smooth curve through given places: between two of them a cubic whose directions there are
// those of the neighbours. page/curve_ink.js draws the same one as an SVG path: change both.
class smooth {
public:
  explicit constexpr smooth(std::span<const place> through) noexcept : through_(through) {}

  struct step {
    place at, way; // the place, and the direction of the curve, of any length
  };
  // `part`, 0 to 1, of the way from place `from` to the next.
  [[nodiscard]] constexpr step at(std::size_t from, float part) const noexcept {
    const place a = through_[from], b = through_[from + 1], u = way_at(from), v = way_at(from + 1);
    const auto on = [part](float p, float q, float s, float t) {
      const float c = 3 * (q - p) - 2 * s - t, d = 2 * (p - q) + s + t;
      return place{p + part * (s + part * (c + part * d)), s + part * (2 * c + part * 3 * d)};
    };
    const place x = on(a.across, b.across, u.across, v.across),
                y = on(a.down, b.down, u.down, v.down);
    return {{x.across, y.across}, {x.down, y.down}};
  }

private:
  // At an end it is that of the parabola through the three places there.
  [[nodiscard]] constexpr place way_at(std::size_t i) const noexcept {
    const std::size_t last = through_.size() - 1;
    if (last == 1)
      return {through_[1].across - through_[0].across, through_[1].down - through_[0].down};
    if (i != 0 && i != last)
      return {(through_[i + 1].across - through_[i - 1].across) / 2,
              (through_[i + 1].down - through_[i - 1].down) / 2};
    const float sign = i == 0 ? 0.5f : -0.5f;
    const place a = through_[i], b = through_[i == 0 ? 1 : last - 1],
                c = through_[i == 0 ? 2 : last - 2];
    return {(4 * b.across - 3 * a.across - c.across) * sign,
            (4 * b.down - 3 * a.down - c.down) * sign};
  }
  std::span<const place> through_;
};

// The part of a picture that may be drawn on.
struct window {
  float left = 0, top = 0, right = 0, bottom = 0;
};

struct dashes {
  float on = 0, off = 0; // along the curve; with neither the line is whole
};
enum class ends : std::uint8_t { flat, round };

// The edges of one shape, at most `Most`.
template <std::size_t Most>
class shape {
public:
  constexpr void clear() noexcept {
    count_ = 0;
    full_ = false;
  }
  // Whether there were more edges than fit: the shape then lacks some and is not to be drawn.
  [[nodiscard]] constexpr bool full() const noexcept { return full_; }

  // A stroke along the smooth curve through the places.
  void stroke(std::span<const place> through, float width, ends end = ends::flat,
              dashes pattern = {}) noexcept {
    const float half = width / 2;
    const bool whole = !(pattern.on > 0 && pattern.off > 0);
    pen now, last;
    bool down = true;
    float left = pattern.on; // to the next end of a dash
    walk(through, [&](place at, place way, bool first) {
      const float size = length(way);
      now = {at, size > 0 ? place{-way.down / size * half, way.across / size * half} : last.side};
      if (first) {
        begin(now, half, end);
        last = now;
        return;
      }
      float far = whole ? 0 : length({now.at.across - last.at.across, now.at.down - last.at.down});
      while (!whole && far > left) {
        const pen cut = between(last, now, left / far);
        if (down) {
          sides(last, cut);
          finish(cut, half, end);
        } else {
          begin(cut, half, end);
        }
        far -= left;
        last = cut;
        down = !down;
        left = down ? pattern.on : pattern.off;
      }
      left -= far;
      if (down)
        sides(last, now);
      last = now;
    });
    if (down && through.size() > 1)
      finish(now, half, end);
  }

  // The area between two smooth curves that begin at one x and end at one x.
  void between(std::span<const place> one, std::span<const place> other) noexcept {
    for (const auto& [through, turn] : {std::pair{one, 1}, std::pair{other, -1}}) {
      place last;
      walk(through, [&](place at, place, bool first) {
        if (!first)
          add(last, at, turn);
        last = at;
      });
    }
  }

private:
  template <std::size_t>
  friend class coverage;
  static constexpr std::int32_t none = -1;
  struct edge {
    float from, to;    // in x, from < to
    float high, slope; // y at `from`, and what it gains for each x
    std::int32_t turn; // 1 for an edge to the right, -1 for one to the left
    std::int32_t next; // coverage's own list
  };
  struct pen {
    place at, side; // `side` goes from the middle of the line to its edge
  };

  static float length(place v) noexcept {
    return static_cast<float>(
        vtr::fmath::sqrt(double{v.across} * v.across + double{v.down} * v.down));
  }
  static constexpr pen between(const pen& a, const pen& b, float part) noexcept {
    const auto on = [part](place p, place q) {
      return place{p.across + (q.across - p.across) * part, p.down + (q.down - p.down) * part};
    };
    return {on(a.at, b.at), on(a.side, b.side)};
  }
  static constexpr place off(const pen& p, float by) noexcept {
    return {p.at.across + p.side.across * by, p.at.down + p.side.down * by};
  }

  // Calls `to(place, direction, whether it is the first)` along the curve, in short steps.
  template <class To>
  static void walk(std::span<const place> through, To&& to) noexcept {
    if (through.size() < 2)
      return;
    const smooth curve(through);
    const auto first = curve.at(0, 0);
    to(first.at, first.way, true);
    place way = first.way;
    for (std::size_t i = 0; i + 1 < through.size(); ++i) {
      const float far = length(
          {through[i + 1].across - through[i].across, through[i + 1].down - through[i].down});
      const place then = curve.at(i, 1).way;
      const float size = length(way) * length(then);
      const float turn = size > 0 ? (way.across * then.down - way.down * then.across) / size : 0;
      way = then;
      // More where it turns: at a tenth of a radian a step, an edge 10 pixels from the middle of
      // its bend is off by 1/80.
      const int steps = 1 + static_cast<int>(std::min(far / 2, 127.0f)) +
                        static_cast<int>(10 * (turn < 0 ? -turn : turn));
      for (int k = 1; k <= steps; ++k) {
        const auto next = curve.at(i, static_cast<float>(k) / static_cast<float>(steps));
        to(next.at, next.way, false);
      }
    }
  }

  constexpr void add(place a, place b, int turn = 1) noexcept {
    if (a.across == b.across)
      return; // no slice's middle can lie on it
    if (count_ == Most) {
      full_ = true;
      return;
    }
    if (a.across > b.across) {
      std::swap(a, b);
      turn = -turn;
    }
    edges_[count_++] = {a.across, b.across, a.down, (b.down - a.down) / (b.across - a.across),
                        turn,     none};
  }
  constexpr void sides(const pen& a, const pen& b) noexcept {
    add(off(a, 1), off(b, 1));
    add(off(b, -1), off(a, -1));
  }
  void begin(const pen& p, float half, ends end) noexcept { cap(p, half, end, -1); }
  void finish(const pen& p, float half, ends end) noexcept { cap(p, half, end, 1); }
  // From one side to the other around the end of the line: the last for `sign` 1, else the first.
  void cap(const pen& p, float half, ends end, float sign) noexcept {
    const place a = off(p, sign), b = off(p, -sign);
    if (end == ends::flat) {
      add(a, b);
      return;
    }
    const int steps = 4 + static_cast<int>(half * 2);
    place last = a;
    for (int k = 1; k <= steps; ++k) {
      const double turn = 3.14159265358979323846 * k / steps;
      const float c = static_cast<float>(vtr::fmath::cos(turn)) * sign;
      const float s = static_cast<float>(vtr::fmath::sin(turn)) * sign;
      const place next = k == steps ? b
                                    : place{p.at.across + p.side.across * c + p.side.down * s,
                                            p.at.down + p.side.down * c - p.side.across * s};
      add(last, next);
      last = next;
    }
  }

  edge edges_[Most]{}; // the first count_ of them, in no order
  std::size_t count_ = 0;
  bool full_ = false; // one more was to come
};

// Goes over a shape column by column, from the window's left.
template <std::size_t Most>
class coverage {
public:
  // The slices of a column, and of one with an edge steeper than `steep`.
  static constexpr int coarse = 4, fine = 16;
  static constexpr float steep = 8;

  // Begins at the column `begin`. `heads` has a number for each column of the picture and `rows`
  // one for each row and two more, all 0 of them; both are used until the last column.
  coverage(shape<Most>& of, const window& inside, std::span<std::int32_t> heads,
           std::span<float> rows, int begin = 0) noexcept
      : of_(of), inside_(inside), heads_(heads), rows_(rows) {
    std::ranges::fill(heads_, of_.none);
    const auto first = static_cast<float>(begin), last = static_cast<float>(heads_.size());
    for (std::size_t i = 0; i < of_.count_; ++i) {
      auto& each = of_.edges_[i];
      if (each.to <= first || each.from >= last)
        continue;
      auto& head = heads_[static_cast<std::size_t>(std::max(each.from, first))];
      each.next = head;
      head = static_cast<std::int32_t>(i);
    }
  }

  // The rows of a column that the shape touches: from `first` to before `end`. Those from `whole`
  // to before `whole_end`, if there are any, it covers wholly.
  struct touched {
    int first = 0, end = 0, whole = 0, whole_end = 0;
  };
  // Of each column in turn, from the first one that is asked for. The coverage, 0 to 1, of those
  // rows but the whole ones is in `rows` until `wipe`.
  touched column(int x) noexcept {
    take(x);
    low_ = static_cast<int>(rows_.size());
    high_ = -1;
    whole_ = 0;
    whole_end_ = low_;
    single_ = true;
    if (active_ == of_.none)
      return {};
    const int slices = static_cast<float>(x) < steep_until_ ? fine : coarse;
    wide_ = 1 / static_cast<float>(slices);
    for (int k = 0; k < slices; ++k)
      slice(static_cast<float>(x) + (static_cast<float>(k) + 0.5f) * wide_);
    if (high_ < low_)
      return {};
    if (!single_ || whole_ >= whole_end_)
      whole_ = whole_end_ = high_ + 1;
    float sum = 0;
    const auto add_up = [&](int first, int end) {
      for (int y = first; y < end; ++y) {
        sum += rows_[static_cast<std::size_t>(y)];
        // What rounding leaves is nothing, or all.
        rows_[static_cast<std::size_t>(y)] = sum < 0.001f ? 0 : sum > 0.999f ? 1 : sum;
      }
    };
    add_up(low_, whole_);
    add_up(whole_end_, high_ + 1);
    const int height = static_cast<int>(rows_.size()) - 2;
    return {low_, std::min(high_ + 1, height), std::min(whole_, height),
            std::min(whole_end_, height)};
  }
  void wipe() noexcept {
    for (int y = low_; y < whole_; ++y)
      rows_[static_cast<std::size_t>(y)] = 0;
    for (int y = whole_end_; y <= high_; ++y)
      rows_[static_cast<std::size_t>(y)] = 0;
  }

private:
  // Brings the list of the edges in this column up to date.
  void take(int x) noexcept {
    const auto left = static_cast<float>(x);
    std::int32_t* link = &active_;
    while (*link != of_.none) {
      auto& each = of_.edges_[*link];
      if (each.to <= left)
        *link = each.next;
      else
        link = &each.next;
    }
    *link = heads_[static_cast<std::size_t>(x)];
    for (std::int32_t i = *link; i != of_.none; i = of_.edges_[i].next)
      if (const auto& each = of_.edges_[i]; each.slope > steep || each.slope < -steep)
        steep_until_ = std::max(steep_until_, each.to);
  }

  // Adds the parts of a slice that are inside: where the edges above turn more one way.
  void slice(float middle) noexcept {
    if (middle < inside_.left || middle > inside_.right) {
      single_ = false;
      return;
    }
    crossing found[most_crossings];
    int count = 0;
    for (std::int32_t i = active_; i != of_.none; i = of_.edges_[i].next) {
      const auto& each = of_.edges_[i];
      if (middle < each.from || middle >= each.to || count == most_crossings)
        continue;
      const crossing one{each.high + (middle - each.from) * each.slope, each.slope, each.turn};
      int at = count++;
      for (; at > 0 && found[at - 1].down > one.down; --at)
        found[at] = found[at - 1];
      found[at] = one;
    }
    std::int32_t turns = 0;
    int spans = 0;
    crossing from{};
    for (int i = 0; i < count; ++i) {
      if (turns == 0)
        from = found[i];
      turns += found[i].turn;
      if (turns == 0)
        spans += span(from, found[i]);
    }
    single_ = single_ && spans == 1;
  }
  static constexpr int most_crossings = 96;
  struct crossing { // of an edge with the middle of a slice
    float down, slope;
    std::int32_t turn;
  };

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
  struct reached { // rows of `rows_`
    int first, last;
  };
  // An edge in a slice: what is below it has a slice more, or less. The sum over the rows above a
  // row then gives its coverage.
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
    rows_[static_cast<std::size_t>(row)] += more * (1 - part);
    rows_[static_cast<std::size_t>(row) + 1] += more * part;
  }

  shape<Most>& of_;
  window inside_;
  std::span<std::int32_t> heads_;
  std::span<float> rows_;
  std::int32_t active_ = -1;
  // Of the column: the first and the last row that something was put into, and those that lie
  // wholly inside, if each slice had one part inside, which `single_` says.
  int low_ = 0, high_ = -1;
  int whole_ = 0, whole_end_ = 0;
  bool single_ = false;
  float wide_ = 0;        // a slice
  float steep_until_ = 0; // where the last steep edge ends
};

} // namespace ink
