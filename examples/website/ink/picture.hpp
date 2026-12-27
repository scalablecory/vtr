// A picture of shapes (coverage.hpp) on a page's ground, for a canvas that lies on the page. The
// pixel that an edge goes through gets the colors on its two sides mixed as light is, by the share
// of it that each has (canvas::linear_of). A browser mixes the numbers of the colors, and its half
// covered pixel of white on black has a fifth of white's light where it should have half.
//
// Inside, a translucent shape has the color that a browser gives it, over what is under it: its
// strength is a choice of the page's, no share of a pixel, and the same color stands beside the
// picture where the page names the shape.
//
// Three layers, from the ground up: `under`, one shape; the middle, any number of them, worked out
// once and kept, both over the bare ground and over that shape; `over`, one shape. So what moves,
// the first and the last, costs little.
//
// Every pixel that a shape touches is opaque, with the ground worked in, the others are clear. The
// ground is one color with thin upright and level lines, which the browser draws too: here they
// are mixed as it does it, so that a line goes on through a translucent shape.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/canvas/light.hpp>

#include "coverage.hpp"

namespace ink {

// A color as the canvas has its numbers, 0xRRGGBB, in sRGB or Display P3, whose curve is the same;
// and its opacity, 0 to 1.
struct paint {
  std::uint32_t color = 0;
  float strength = 1;
};

// Two colors mixed by their numbers, as a browser does: `share` of `b`.
[[nodiscard]] constexpr std::uint32_t mix_numbers(std::uint32_t a, std::uint32_t b,
                                                  float share) noexcept {
  std::uint32_t out = 0;
  for (int shift = 0; shift <= 16; shift += 8) {
    const auto p = static_cast<float>((a >> shift) & 0xff);
    const auto q = static_cast<float>((b >> shift) & 0xff);
    out |= static_cast<std::uint32_t>(p + (q - p) * share + 0.5f) << shift;
  }
  return out;
}
// Two colors mixed as light is, for a pixel of which `b` covers `share`.
[[nodiscard]] constexpr std::uint32_t mix_light(std::uint32_t a, std::uint32_t b,
                                                float share) noexcept {
  std::uint32_t out = 0;
  for (int shift = 0; shift <= 16; shift += 8) {
    const auto p = static_cast<float>(vtr::canvas::linear_of[(a >> shift) & 0xff]);
    const auto q = static_cast<float>(vtr::canvas::linear_of[(b >> shift) & 0xff]);
    const auto light = static_cast<unsigned>(p + (q - p) * share + 0.5f);
    out |= std::uint32_t{vtr::canvas::srgb_code(light)} << shift;
  }
  return out;
}
// What a pixel of the color `on` becomes when a shape covers `share` of it.
[[nodiscard]] constexpr std::uint32_t painted(std::uint32_t on, const paint& with,
                                              float share) noexcept {
  const std::uint32_t inside =
      with.strength >= 1 ? with.color : mix_numbers(on, with.color, with.strength);
  return share >= 1 ? inside : mix_light(on, inside, share);
}

// `Most` is of the edges of a shape.
template <std::size_t Most>
class picture {
public:
  static constexpr int most_side = 1 << 13;
  static constexpr std::size_t most_lines = 16;

  // The bytes that a picture of this size needs, at a place for numbers of 32 bits.
  [[nodiscard]] static constexpr std::size_t bytes_for(int width, int height) noexcept {
    const auto w = static_cast<std::size_t>(width), h = static_cast<std::size_t>(height);
    return 4 * (5 * w * h + 12 * w + 2 * h + 4);
  }

  // Takes a size, each side 1 to most_side, and the memory for it, all 0, until the next one.
  // `prepare` comes before the first shape.
  void size(int width, int height, std::span<std::byte> memory) noexcept {
    width_ = width;
    height_ = height;
    const auto w = static_cast<std::size_t>(width), h = static_cast<std::size_t>(height);
    const auto take = [&memory]<class T>(std::span<T>& out, std::size_t count) {
      out = {reinterpret_cast<T*>(memory.data()), count};
      memory = memory.subspan(count * sizeof(T));
    };
    for (planes* each : {&middle_, &settled_}) {
      take(each->bare, w * h);
      take(each->tinted, w * h);
      take(each->used, w);
    }
    take(pixels_, w * h);
    take(drawn_rows_, w);
    take(heads_[0], w);
    take(heads_[1], w);
    take(cover_[0], h + 2);
    take(cover_[1], h + 2);
    inside_ = {0, 0, static_cast<float>(width), static_cast<float>(height)};
    lines_ = 0;
  }

  // No shape goes beyond these places.
  void clip(const window& to) noexcept {
    inside_ = {std::max(to.left, 0.0f), std::max(to.top, 0.0f),
               std::min(to.right, static_cast<float>(width_)),
               std::min(to.bottom, static_cast<float>(height_))};
  }
  // The ground, without lines.
  void ground(std::uint32_t color) noexcept {
    ground_ = color;
    lines_ = 0;
  }
  // A line of the ground: a rectangle that goes across the whole picture, `upright` or level, from
  // one place to the other. Beyond most_lines there are none.
  void line(bool upright, float from, float to, std::uint32_t color) noexcept {
    if (lines_ < most_lines)
      line_[lines_++] = {from, to, color, upright};
  }
  // Takes the ground and its lines as they were told, and the paint of `under`. The middle is then
  // empty.
  void prepare(const paint& under) noexcept {
    for (int y = 0; y < height_; ++y) {
      const std::uint32_t level = with_lines(ground_, false, y);
      std::fill_n(&middle_.bare[at(0, y)], width_, level);
      std::fill_n(&middle_.tinted[at(0, y)], width_, painted(level, under, 1));
    }
    for (int x = 0; x < width_; ++x) {
      if (std::none_of(line_, line_ + lines_,
                       [x](const auto& each) { return share_of(each, true, x) > 0; }))
        continue;
      for (int y = 0; y < height_; ++y) {
        std::uint32_t& here = middle_.bare[at(x, y)];
        here = with_lines(here, true, x);
        middle_.tinted[at(x, y)] = painted(here, under, 1);
      }
    }
    std::ranges::fill(middle_.used, rows{0, height_});
    settle();
    std::ranges::fill(middle_.used, rows{});
    std::ranges::fill(settled_.used, rows{});
    fresh_ = true;
  }

  [[nodiscard]] shape<Most>& under() noexcept { return under_; }
  [[nodiscard]] shape<Most>& over() noexcept { return over_; }

  // The shapes that are in the middle now stay there until the next `prepare`.
  void settle() noexcept { copy(middle_, settled_); }
  // Takes the others out of it.
  void clear_middle() noexcept {
    copy(settled_, middle_);
    fresh_ = true;
  }
  // Lays a shape on those of the middle.
  void lay(shape<Most>& each, const paint& with) noexcept {
    coverage<Most> sweep(each, inside_, heads_[0], cover_[0]);
    for (int x = 0; x < width_; ++x) {
      const auto rows_here = sweep.column(x);
      for (int y = rows_here.first; y < rows_here.end; ++y) {
        const float share = share_in(rows_here, 0, y);
        if (share == 0)
          continue;
        for (const auto& plane : {middle_.bare, middle_.tinted})
          plane[at(x, y)] = opaque | painted(plane[at(x, y)], with, share);
      }
      sweep.wipe();
      widen(middle_.used[static_cast<std::size_t>(x)], {rows_here.first, rows_here.end});
    }
    fresh_ = true;
  }

  // Draws all three into the pixels. When the middle is as it was at the last time, and so are both
  // shapes but for the columns from `begin` to before `end`, only those are worked out.
  void draw(const paint& over, int begin, int end) noexcept {
    if (fresh_) {
      begin = 0;
      end = width_;
    }
    begin = std::clamp(begin, 0, width_);
    end = std::clamp(end, begin, width_);
    changed_ = {.left = begin, .right = end};
    coverage<Most> low(under_, inside_, heads_[0], cover_[0], begin);
    coverage<Most> high(over_, inside_, heads_[1], cover_[1], begin);
    for (int x = begin; x < end; ++x) {
      column(x, low.column(x), high.column(x), over);
      low.wipe();
      high.wipe();
    }
    fresh_ = false;
  }
  // Four bytes for each pixel, row by row: red, green, blue, and 255 or, with all others, 0.
  [[nodiscard]] std::span<const std::uint32_t> pixels() const noexcept { return pixels_; }
  // Where the last `draw` changed some: the columns, and the rows, from the first to before the
  // last.
  struct area {
    int left = 0, right = 0, top = 0, bottom = 0;
  };
  [[nodiscard]] const area& changed() const noexcept { return changed_; }

private:
  static constexpr std::uint32_t opaque = 0xff000000;
  using touched = typename coverage<Most>::touched;
  struct rows { // of a column: from `first` to before `end`
    std::int32_t first = 0, end = 0;
  };
  // Of a column as it was drawn: the rows that are not clear, those that a moving shape touches,
  // and those of them that `under` covers wholly and `over` not at all.
  struct column_rows {
    rows all, moving, inside;
  };

  // The share of a pixel that a shape covers, whose coverage has the memory `which`.
  [[nodiscard]] float share_in(const touched& of, std::size_t which, int y) const noexcept {
    return y < of.first || y >= of.end         ? 0
           : y >= of.whole && y < of.whole_end ? 1
                                               : cover_[which][static_cast<std::size_t>(y)];
  }
  void column(int x, const touched& low, const touched& high, const paint& over) noexcept {
    column_rows now{.all = middle_.used[static_cast<std::size_t>(x)],
                    .moving = {low.first, low.end},
                    .inside = {low.whole, low.whole_end}};
    widen(now.moving, {high.first, high.end});
    widen(now.all, now.moving);
    if (high.first < now.inside.end && high.end > now.inside.first)
      now.inside = high.first <= now.inside.first ? rows{high.end, now.inside.end}
                                                  : rows{now.inside.first, high.first};
    column_rows& was = drawn_rows_[static_cast<std::size_t>(x)];
    clear(x, was.all.first, std::min(was.all.end, now.all.first));
    clear(x, std::max(was.all.first, now.all.end), was.all.end);

    // What a moving shape touches or touched, but what was inside and still is.
    rows work = now.all, still{};
    if (!fresh_) {
      work = now.moving;
      widen(work, was.moving);
      still = {std::max(now.inside.first, was.inside.first),
               std::min(now.inside.end, was.inside.end)};
    }
    if (still.first >= still.end)
      still = {work.end, work.end};
    pixels_of(x, {work.first, still.first}, now, low, high, over);
    pixels_of(x, {still.end, work.end}, now, low, high, over);
    widen(work, fresh_ ? was.all : rows{});
    if (work.first < work.end) {
      changed_.top = changed_.bottom == 0 ? work.first : std::min(changed_.top, work.first);
      changed_.bottom = std::max(changed_.bottom, work.end);
    }
    was = now;
  }
  void pixels_of(int x, const rows& which, const column_rows& now, const touched& low,
                 const touched& high, const paint& over) noexcept {
    for (int y = std::max(which.first, now.all.first); y < std::min(which.end, now.all.end); ++y) {
      const float one = share_in(low, 0, y), two = share_in(high, 1, y);
      std::uint32_t seen = one >= 1 ? opaque | middle_.tinted[at(x, y)] : middle_.bare[at(x, y)];
      if (one > 0 && one < 1)
        seen = opaque | mix_light(seen, middle_.tinted[at(x, y)], one);
      if (two > 0)
        seen = opaque | painted(seen, over, two);
      pixels_[at(x, y)] = as_bytes(seen);
    }
  }
  struct ground_line {
    float from, to;
    std::uint32_t color;
    bool upright;
  };

  [[nodiscard]] std::size_t at(int x, int y) const noexcept {
    return static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) +
           static_cast<std::size_t>(x);
  }
  static constexpr void widen(rows& all, const rows& by) noexcept {
    if (by.first >= by.end)
      return;
    all =
        all.first >= all.end ? by : rows{std::min(all.first, by.first), std::max(all.end, by.end)};
  }
  void clear(int x, int first, int end) noexcept {
    for (int y = first; y < end; ++y)
      pixels_[at(x, y)] = 0;
  }
  static constexpr std::uint32_t as_bytes(std::uint32_t seen) noexcept {
    if (seen < opaque)
      return 0;
    return (seen & 0xff00ff00) | ((seen >> 16) & 0xff) | ((seen & 0xff) << 16);
  }

  // The share of the pixels at `place` that a line covers, if it is one of these.
  static constexpr float share_of(const ground_line& each, bool upright, int place) noexcept {
    const auto from = static_cast<float>(place);
    return each.upright != upright
               ? 0
               : std::max(0.0f, std::min(each.to, from + 1) - std::max(each.from, from));
  }
  // `color` with the lines that are upright, or level, on it.
  [[nodiscard]] std::uint32_t with_lines(std::uint32_t color, bool upright,
                                         int place) const noexcept {
    for (std::size_t i = 0; i < lines_; ++i)
      color = mix_numbers(color, line_[i].color, share_of(line_[i], upright, place));
    return color;
  }
  // The middle over the bare ground, and over `under`: colors as a paint has them, with `opaque`
  // where a shape is; and the rows of each column that have shapes.
  struct planes {
    std::span<std::uint32_t> bare, tinted;
    std::span<rows> used;
  };
  // Makes `to` what `from` is; they differ only where the middle has shapes.
  void copy(const planes& from, const planes& to) noexcept {
    for (int x = 0; x < width_; ++x) {
      const auto column = static_cast<std::size_t>(x);
      const rows used = middle_.used[column];
      for (int y = used.first; y < used.end; ++y) {
        to.bare[at(x, y)] = from.bare[at(x, y)];
        to.tinted[at(x, y)] = from.tinted[at(x, y)];
      }
      to.used[column] = from.used[column];
    }
  }

  int width_ = 0, height_ = 0;
  window inside_;
  std::uint32_t ground_ = 0;
  ground_line line_[most_lines]{};
  std::size_t lines_ = 0;
  // All that a new picture holds is 0, or the module's file would have the room for the edges.
  shape<Most> under_, over_;
  bool fresh_ = false; // the middle is another than at the last `draw`
  area changed_;
  // In the memory that `size` took.
  planes middle_, settled_;
  std::span<std::uint32_t> pixels_;
  std::span<column_rows> drawn_rows_;
  std::array<std::span<std::int32_t>, 2> heads_;
  std::array<std::span<float>, 2> cover_;
};

} // namespace ink
