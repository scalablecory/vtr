// A shape in a picture: strokes of a width along smooth curves, dashed ones, and areas between two
// curves. What the shape covers twice counts once, so lines of one shape that cross or lie on each
// other are no darker there. sweep.hpp says how much of each pixel it covers.
//
// A shape is a list of edges, in memory of the caller's, and says how many bytes it needs:
//
//   raster::shape line(320, 240);          // without memory it only counts
//   line.stroke(places, 5);
//   std::vector<std::byte> memory(line.bytes());
//   line.use(320, 240, memory);            // empty, with room for the same again
//   line.stroke(places, 5);
//
// Places are as curve.hpp has them. Where one is no number, a stroke or an area has a gap. The work
// for a piece between two places has a bound, wherever they are: `most_steps` steps, and with
// dashes one more for each end of a dash that is not far beyond the window.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

#include <vtr/core/panic.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/fmath/sqrt.hpp>
#include <vtr/raster/curve.hpp>

namespace vtr::raster {

// The largest width and height of a picture.
inline constexpr int most_side = 1 << 15;

// The part of a picture in which shapes are drawn. What goes beyond the picture counts as its end.
struct window {
  float left = 0, top = 0, right = 0, bottom = 0;
};

// A pattern along a stroke, which begins with a dash. A line is whole when `on` or `off` is not
// above 0, or when round ends leave less than 1/100 of a pixel of the gap. A pattern shorter than a
// pixel is made one pixel long, with the same share of dashes.
struct dashes {
  float on = 0, off = 0;
};
// How a stroke ends, and each of its dashes. A round end goes on by half the stroke's width.
enum class ends : std::uint8_t { flat, round };

namespace detail {
inline constexpr std::int32_t no_edge = -1;
struct edge {
  float from, to;    // in x, from < to
  float high, slope; // y at `from`, and what it gains for each x
  std::int32_t turn; // 1 for an edge to the right, -1 for one to the left
  std::int32_t next; // of a list that a sweep makes
};
} // namespace detail

// The bytes that a shape of so many edges needs in a picture of this size, wherever they lie.
[[nodiscard]] constexpr std::size_t bytes_for(int width, int height, std::size_t edges) noexcept {
  VTR_ASSERT(width >= 0 && height >= 0 && width <= most_side && height <= most_side);
  const auto sides = static_cast<std::size_t>(width) + static_cast<std::size_t>(height);
  return alignof(detail::edge) - 1 + 4 * (sides + 2) + sizeof(detail::edge) * edges;
}

// One shape, for a picture of up to most_side pixels each way; a side of 0 has nothing to cover.
// It is empty at first. The memory must outlive it.
class shape {
public:
  shape() noexcept = default; // for a picture without pixels, until `use`
  shape(int width, int height, std::span<std::byte> memory = {}) noexcept {
    use(width, height, memory);
  }
  shape(const shape&) = delete;
  shape& operator=(const shape&) = delete;

  // Takes another size and other memory. The shape is empty then, and its window the picture.
  void use(int width, int height, std::span<std::byte> memory) noexcept {
    const std::size_t least = bytes_for(width, height, 0);
    width_ = width;
    height_ = height;
    columns_ = {};
    rows_ = {};
    edges_ = {};
    has_room_ = memory.size() >= least;
    if (has_room_) {
      const auto off = reinterpret_cast<std::uintptr_t>(memory.data()) % alignof(detail::edge);
      std::byte* at = memory.data() + (off == 0 ? 0 : alignof(detail::edge) - off);
      const auto take = [&at]<class T>(std::span<T>& out, std::size_t count) {
        out = {reinterpret_cast<T*>(at), count};
        at += count * sizeof(T);
      };
      take(columns_, static_cast<std::size_t>(width));
      take(rows_, static_cast<std::size_t>(height) + 2);
      take(edges_, (memory.size() - least) / sizeof(detail::edge));
    }
    clip({0, 0, static_cast<float>(width), static_cast<float>(height)});
  }
  // Draws in this window from now on. The shape is empty then.
  void clip(const window& to) noexcept {
    const auto right = static_cast<float>(width_), bottom = static_cast<float>(height_);
    // In this order a side that is no number is the picture's.
    inside_ = {to.left > 0 ? to.left : 0, to.top > 0 ? to.top : 0,
               to.right < right ? to.right : right, to.bottom < bottom ? to.bottom : bottom};
    begins_ = static_cast<float>(static_cast<int>(std::min(inside_.left, right)));
    const float last = std::max(inside_.right, 0.0f);
    ends_ = static_cast<float>(static_cast<int>(last));
    ends_ += ends_ < last ? 1 : 0;
    clear();
  }
  // Takes everything out of it.
  void clear() noexcept { wanted_ = 0; }

  // The bytes that it needs for what was put in since it was empty.
  [[nodiscard]] std::size_t bytes() const noexcept { return bytes_for(width_, height_, wanted_); }
  // Whether it has them. When not, it lacks edges, and covers nothing at all.
  [[nodiscard]] bool fits() const noexcept { return has_room_ && wanted_ <= edges_.size(); }

  [[nodiscard]] int width() const noexcept { return width_; }
  [[nodiscard]] int height() const noexcept { return height_; }

  // A stroke along the smooth curve through the places; through two it is a straight line, and a
  // single one with round ends a disk. Nothing when `width` is not above 0; one above most_side
  // counts as that.
  void stroke(std::span<const place> through, float width, ends end = ends::flat,
              dashes pattern = {}) noexcept {
    if (!(width > 0))
      return;
    const float half = std::min(width, static_cast<float>(most_side)) / 2;
    pattern = drawable(pattern, half, end);
    each_run(
        through.size(), [&](std::size_t i) { return is_place(through[i]); },
        [&](std::size_t first, std::size_t count) {
          stroke_run(through.subspan(first, count), half, end, pattern);
        });
  }

  // The area between two smooth curves, closed by a straight line at either end. They can have
  // another number of places each; then there is none when one of all places is no number.
  void between(std::span<const place> one, std::span<const place> other) noexcept {
    const auto close = [this](std::span<const place> a, std::span<const place> b) {
      const place begins = follow(a, 1), ends = follow(b, -1);
      add(begins, ends);
      add(within_reach(b.front()), within_reach(a.front()));
    };
    if (one.empty() || other.empty())
      return;
    if (one.size() == other.size())
      each_run(
          one.size(), [&](std::size_t i) { return is_place(one[i]) && is_place(other[i]); },
          [&](std::size_t first, std::size_t count) {
            close(one.subspan(first, count), other.subspan(first, count));
          });
    else if (std::ranges::all_of(one, is_place) && std::ranges::all_of(other, is_place))
      close(one, other);
  }

  // A piece between two places has at most so many steps.
  static constexpr int most_steps = 148;

private:
  friend class sweep;
  friend struct sweep_parts;
  struct pen {
    place at, side; // `side` goes from the middle of the line to its edge
  };

  static float length(place v) noexcept {
    return static_cast<float>(fmath::sqrt(double{v.across} * v.across + double{v.down} * v.down));
  }
  static constexpr pen middle(const pen& a, const pen& b, float part) noexcept {
    const auto on = [part](place p, place q) {
      return place{p.across + (q.across - p.across) * part, p.down + (q.down - p.down) * part};
    };
    return {on(a.at, b.at), on(a.side, b.side)};
  }
  static constexpr place off(const pen& p, float by) noexcept {
    return {p.at.across + p.side.across * by, p.at.down + p.side.down * by};
  }
  // As it is drawn: 0 and 0 for a whole line, else at least a pixel long.
  static constexpr dashes drawable(dashes pattern, float half, ends end) noexcept {
    if (!(pattern.on > 0 && pattern.off > 0))
      return {};
    if (const float all = pattern.on + pattern.off; all < 1)
      pattern = {pattern.on / all, pattern.off / all};
    // Between two round ends so near to each other the line's edge has a notch of off * off / 8 /
    // half pixels: when that is below 1/100, nobody sees the thousands of ends.
    return end == ends::round && pattern.off * pattern.off < 0.08f * half ? dashes{} : pattern;
  }

  // Calls run(first, count) for each run of indices below `size` that are `good`.
  template <class Good, class Run>
  static constexpr void each_run(std::size_t size, Good good, Run run) noexcept {
    for (std::size_t i = 0; i < size; ++i) {
      const std::size_t first = i;
      while (i < size && good(i))
        ++i;
      if (i > first)
        run(first, i - first);
    }
  }

  // Steps of 1.5 pixels along a piece whose directions at both ends are `one` and `other` long; but
  // fewer when the curve is then nowhere farther than `astray` from the straight line between two
  // of them. What it is off by is at most an eighth of the square of a step's part times the second
  // derivative, which has its largest value at one of the ends.
  static int steps_of(const smooth::piece& piece, float one, float other) noexcept {
    constexpr float astray = 1.0f / 500;
    const float straight =
        length({piece.to.across - piece.from.across, piece.to.down - piece.from.down});
    // It goes far between places that are nearer to each other than to their neighbours.
    const float wide = (one + other) / 3, far = wide > straight ? 2 * wide : straight;
    const int enough = 1 + static_cast<int>(std::min(far / 1.5f, 127.0f));
    const auto squared = [](place v) { return v.across * v.across + v.down * v.down; };
    const auto second = [&piece](float leaves, float arrives) {
      const auto of = [=](float p, float q, float s, float t) {
        return 6 * (q - p) - leaves * s - arrives * t;
      };
      return place{
          of(piece.from.across, piece.to.across, piece.leaves.across, piece.arrives.across),
          of(piece.from.down, piece.to.down, piece.leaves.down, piece.arrives.down)};
    };
    const float most = std::max(squared(second(4, 2)), squared(second(2, 4)));
    const auto near_enough = [most](float parts) {
      return most <= 64 * astray * astray * (parts * parts) * (parts * parts);
    };
    // Of a straight one too no step is long, so that `dash` can leave out those beside the window.
    int steps = 1 + static_cast<int>(std::min(straight / 512, 127.0f));
    while (steps < enough && !near_enough(static_cast<float>(steps)))
      ++steps;
    return steps;
  }

  // Calls `to(place, direction)` along the curve, in short steps from the second place on.
  template <class To>
  static void walk(std::span<const place> through, To&& to) noexcept {
    const smooth curve(through);
    place then; // the direction at the end of a piece
    for (std::size_t i = 0; i + 1 < through.size(); ++i) {
      if (through[i] == through[i + 1])
        continue; // before `after`, which looks past all that are the same
      const auto piece = curve.after(i);
      if (piece.from == piece.to)
        continue;
      const place way = then == place{} ? piece.leaves : then;
      then = piece.at(1).way;
      const float one = length(way), other = length(then), size = one * other;
      const float sine = size > 0 ? (way.across * then.down - way.down * then.across) / size : 0;
      const float bend = sine < 0 ? -sine : sine;
      const bool back = way.across * then.across + way.down * then.down < 0;
      // More where it turns: at a tenth of a radian a step, an edge 10 pixels from the middle of
      // its bend is off by 1/80.
      const int steps =
          steps_of(piece, one, other) + static_cast<int>(10 * (back ? 2 - bend : bend));
      for (int k = 1; k <= steps; ++k) {
        const auto next = piece.at(static_cast<float>(k) / static_cast<float>(steps));
        to(next.at, next.way);
      }
    }
  }

  void stroke_run(std::span<const place> through, float half, ends end, dashes pattern) noexcept {
    const auto pen_at = [half](place at, place way) {
      const float size = length(way);
      return pen{at, {-way.down / size * half, way.across / size * half}};
    };
    const place first = within_reach(through.front());
    std::size_t other = 1; // the first place that is another one
    while (other < through.size() && within_reach(through[other]) == first)
      ++other;
    if (other == through.size()) {
      if (end == ends::round)
        disk(first, half);
      return;
    }
    const auto piece = smooth(through).after(other - 1);
    const place ahead{piece.to.across - first.across, piece.to.down - first.down};
    pen last = pen_at(first, piece.leaves == place{} ? ahead : piece.leaves);
    begin(last, half, end);
    bool down = true;
    float left = pattern.on; // to the next end of a dash
    walk(through, [&](place at, place way) {
      const pen now = way == place{} ? pen{at, last.side} : pen_at(at, way);
      if (down && bends(last, now, half))
        disk(last.at, half);
      if (pattern.on > 0)
        dash(last, now, half, end, pattern, down, left);
      else
        sides(last, now);
      last = now;
    });
    if (down)
      finish(last, half, end);
  }
  // One step of a dashed line: `down` within a dash, which ends, or the next begins, after `left`.
  void dash(pen last, const pen& now, float half, ends end, dashes pattern, bool& down,
            float& left) noexcept {
    float far = length({now.at.across - last.at.across, now.at.down - last.at.down});
    if (const float all = pattern.on + pattern.off;
        far > 16 * all && beyond(last.at, now.at, half)) {
      // A long way that nobody sees: only where in the pattern it ends counts.
      if (down)
        finish(last, half, end);
      const float gone = far + (down ? pattern.on : all) - left;
      const float part = gone - all * static_cast<float>(static_cast<int>(gone / all));
      down = part < pattern.on;
      left = std::max((down ? pattern.on : all) - part, 0.0f);
      if (down)
        begin(now, half, end);
      return;
    }
    while (far > left) {
      const pen cut = middle(last, now, left / far);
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
  }
  // Whether the line turns so sharply in this step that its outer edge, straight from one side to
  // the next, would leave out more than about 1/20 of a pixel. A disk fills that.
  static bool bends(const pen& a, const pen& b, float half) noexcept {
    const place by{b.side.across - a.side.across, b.side.down - a.side.down};
    return by.across * by.across + by.down * by.down > 0.4f * half;
  }
  void disk(place at, float half) noexcept {
    const pen across{at, {0, half}};
    begin(across, half, ends::round);
    finish(across, half, ends::round);
  }
  // Whether a straight stroke between two places lies wholly on one side of the window.
  [[nodiscard]] bool beyond(place a, place b, float half) const noexcept {
    const float more = half + 1;
    return std::max(a.across, b.across) + more < inside_.left ||
           std::min(a.across, b.across) - more > inside_.right ||
           std::max(a.down, b.down) + more < inside_.top ||
           std::min(a.down, b.down) - more > inside_.bottom;
  }

  // Adds the edges of the curve, and gives its last place.
  place follow(std::span<const place> through, int turn) noexcept {
    place last = within_reach(through.front());
    walk(through, [&](place at, place) {
      add(last, at, turn);
      last = at;
    });
    return last;
  }

  // An upright edge has nothing below it, so there is none.
  void add(place a, place b, int turn = 1) noexcept {
    if (a.across > b.across) {
      std::swap(a, b);
      turn = -turn;
    }
    if (b.across <= begins_ || a.across >= ends_)
      return; // beside the window
    const float wide = b.across - a.across;
    if (wide < 1e-30f)
      return; // the slope of a narrower one can be infinite
    const float slope = (b.down - a.down) / wide;
    if (wanted_++ < edges_.size())
      edges_[wanted_ - 1] = {a.across, b.across, a.down, slope, turn, detail::no_edge};
  }
  void sides(const pen& a, const pen& b) noexcept {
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
    // A step for each half pixel of the radius; beyond 64 as many as leave out 1/200 of a pixel.
    const int steps =
        4 + static_cast<int>(half <= 64 ? half * 2 : 16 * static_cast<float>(fmath::sqrt(half)));
    place last = a;
    for (int k = 1; k <= steps; ++k) {
      const double turn = 3.14159265358979323846 * k / steps;
      const float c = static_cast<float>(fmath::cos(turn)) * sign;
      const float s = static_cast<float>(fmath::sin(turn)) * sign;
      const place next = k == steps ? b
                                    : place{p.at.across + p.side.across * c + p.side.down * s,
                                            p.at.down + p.side.down * c - p.side.across * s};
      add(last, next);
      last = next;
    }
  }

  int width_ = 0, height_ = 0;
  window inside_;
  float begins_ = 0, ends_ = 0; // the columns that the window has a part of, to before the last
  // In the memory: for each column its first edge, and for each row and two more what a sweep adds
  // up; then the edges, in no order.
  std::span<std::int32_t> columns_;
  std::span<float> rows_;
  std::span<detail::edge> edges_;
  std::size_t wanted_ = 0; // edges put in, those too that found no room
  bool has_room_ = false;  // for the columns and the rows
};

} // namespace vtr::raster
