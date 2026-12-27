// A picture of shapes (vtr::raster) on a page's ground, for a canvas that lies on the page. The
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
// the first and the last, costs little. Each column knows the rows in which something was laid or
// drawn (rows.hpp), and only those are worked out again.
//
// Every pixel that a shape touches is opaque, with the ground worked in, the others are clear. The
// ground is one color with thin upright and level lines, which the browser draws too: here they
// are mixed as it does it, so that a line goes on through a translucent shape.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/canvas/light.hpp>
#include <vtr/raster/sweep.hpp>

#include "rows.hpp"

namespace ink {
namespace raster = vtr::raster;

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

class picture {
public:
  static constexpr int most_side = 1 << 13;
  static constexpr std::size_t most_lines = 16;

  // The bytes that a picture of this size needs, at a place for numbers of 32 bits, with shapes of
  // up to `edges` edges.
  [[nodiscard]] static constexpr std::size_t bytes_for(int width, int height,
                                                       std::size_t edges) noexcept {
    const auto w = static_cast<std::size_t>(width), h = static_cast<std::size_t>(height);
    return 4 * 5 * w * h + (sizeof(column_rows) * w + 3) / 4 * 4 +
           2 * raster::bytes_for(width, height, edges);
  }

  // Takes a size, each side 1 to most_side, and the memory for it, all 0, until the next one.
  // `prepare` comes before the first shape.
  void size(int width, int height, std::span<std::byte> memory) noexcept {
    width_ = width;
    height_ = height;
    const auto w = static_cast<std::size_t>(width), h = static_cast<std::size_t>(height);
    const auto take = [&memory]<class T>(std::span<T>& out, std::size_t count) {
      out = {reinterpret_cast<T*>(memory.data()), count};
      memory = memory.subspan((count * sizeof(T) + 3) / 4 * 4);
    };
    for (auto* each : {&middle_.bare, &middle_.tinted, &settled_.bare, &settled_.tinted, &pixels_})
      take(*each, w * h);
    take(rows_, w);
    under_.use(width, height, memory.first(memory.size() / 2));
    over_.use(width, height, memory.last(memory.size() / 2));
    lines_ = 0;
  }

  // No shape goes beyond these places. Both shapes are empty then.
  void clip(const raster::window& to) noexcept {
    under_.clip(to);
    over_.clip(to);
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
    int plain = -1; // a column without an upright line, like all others of them
    for (int x = 0; x < width_; ++x) {
      const bool crossed = std::any_of(
          line_, line_ + lines_, [x](const auto& each) { return share_of(each, true, x) > 0; });
      const planes now = middle_.column(x, height_);
      if (!crossed && plain >= 0) {
        now.take(middle_.column(plain, height_), {0, height_});
      } else {
        for (int y = 0; y < height_; ++y) {
          const auto at = static_cast<std::size_t>(y);
          now.bare[at] = with_lines(with_lines(ground_, false, y), true, x);
          now.tinted[at] = painted(now.bare[at], under, 1);
        }
        plain = crossed ? plain : x;
      }
      settled_.column(x, height_).take(now, {0, height_});
      auto& known = rows_[static_cast<std::size_t>(x)];
      known.laid = {};
      known.changed.add({0, height_});
    }
    fresh_ = true;
  }

  [[nodiscard]] raster::shape& under() noexcept { return under_; }
  [[nodiscard]] raster::shape& over() noexcept { return over_; }

  // The shapes that are in the middle now stay there until the next `prepare`.
  void settle() noexcept { copy_laid(middle_, settled_); }
  // Takes the others out of it.
  void clear_middle() noexcept {
    copy_laid(settled_, middle_);
    fresh_ = true;
  }
  // Lays a shape on those of the middle.
  void lay(raster::shape& each, const paint& with) noexcept {
    for (raster::sweep column(each); column.next();) {
      const raster::touched& touched = column.rows();
      const planes here = middle_.column(column.x(), height_);
      for (int y = touched.first; y < touched.end; ++y) {
        const float share = column.share(y);
        if (share == 0)
          continue;
        for (const auto& plane : {here.bare, here.tinted}) {
          auto& pixel = plane[static_cast<std::size_t>(y)];
          pixel = opaque | painted(pixel, with, share);
        }
      }
      auto& known = rows_[static_cast<std::size_t>(column.x())];
      known.laid.add({touched.first, touched.end});
      known.changed.add({touched.first, touched.end});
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
    changed_ = {};
    raster::sweep low(under_, begin), high(over_, begin);
    for (int x = begin; x < end && low.next() && high.next(); ++x)
      column(low, high, over);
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
  // What is known of a column between two calls. Of the middle: the rows that shapes were laid in
  // since `settle`, and those that are other ones since `draw`. Of the moving shapes as they were
  // drawn last: the rows that one covers in part or `over` at all, and those that `under` covers
  // wholly.
  struct column_rows {
    runs<3> laid, changed, moving;
    rows inside;
  };
  // The middle over the bare ground, and over `under`: colors as a paint has them, with `opaque`
  // where a shape is. Column by column, as they are worked out.
  struct planes {
    std::span<std::uint32_t> bare, tinted;

    [[nodiscard]] planes column(int x, int height) const noexcept {
      const auto tall = static_cast<std::size_t>(height), from = static_cast<std::size_t>(x) * tall;
      return {bare.subspan(from, tall), tinted.subspan(from, tall)};
    }
    // Makes these rows of one column those of another.
    void take(const planes& from, const rows& which) const noexcept {
      const auto first = static_cast<std::size_t>(which.first);
      const auto count = static_cast<std::size_t>(which.end - which.first);
      std::ranges::copy(from.bare.subspan(first, count), bare.begin() + which.first);
      std::ranges::copy(from.tinted.subspan(first, count), tinted.begin() + which.first);
    }
  };

  // A column that both have come to.
  void column(const raster::sweep& under, const raster::sweep& line, const paint& over) noexcept {
    const raster::touched &low = under.rows(), &high = line.rows();
    column_rows& known = rows_[static_cast<std::size_t>(under.x())];
    runs<3> moving;
    moving.add({low.first, low.whole});
    moving.add({low.whole_end, low.end});
    moving.add({high.first, high.end});
    const rows inside{low.whole, low.whole_end}, was = known.inside;
    runs<8> work;
    for (const auto* each : {&known.changed, &known.moving, &moving})
      for (const rows& run : *each)
        work.add(run);
    if (std::max(inside.first, was.first) < std::min(inside.end, was.end)) {
      // Where it was wholly inside and still is, nothing is another one.
      work.add({std::min(inside.first, was.first), std::max(inside.first, was.first)});
      work.add({std::min(inside.end, was.end), std::max(inside.end, was.end)});
    } else {
      work.add(inside);
      work.add(was);
    }
    known.changed = {};
    known.moving = moving;
    known.inside = inside;
    if (work.begin() == work.end())
      return;
    for (const rows& run : work)
      pixels_of(run, under, line, over);
    const int x = under.x(), top = work.begin()->first, bottom = (work.end() - 1)->end;
    if (changed_.right == 0)
      changed_ = {.left = x, .right = x, .top = top, .bottom = bottom};
    changed_ = {.left = changed_.left,
                .right = x + 1,
                .top = std::min(changed_.top, top),
                .bottom = std::max(changed_.bottom, bottom)};
  }
  void pixels_of(const rows& which, const raster::sweep& low, const raster::sweep& high,
                 const paint& over) noexcept {
    const planes here = middle_.column(low.x(), height_);
    const auto wide = static_cast<std::size_t>(width_);
    std::uint32_t* out =
        &pixels_[static_cast<std::size_t>(which.first) * wide + static_cast<std::size_t>(low.x())];
    for (int y = which.first; y < which.end; ++y, out += wide) {
      const float one = low.share(y), two = high.share(y);
      const auto at = static_cast<std::size_t>(y);
      std::uint32_t seen = one >= 1 ? opaque | here.tinted[at] : here.bare[at];
      if (one > 0 && one < 1)
        seen = opaque | mix_light(seen, here.tinted[at], one);
      if (two > 0)
        seen = opaque | painted(seen, over, two);
      *out = as_bytes(seen);
    }
  }
  struct ground_line {
    float from, to;
    std::uint32_t color;
    bool upright;
  };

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
  // Makes `to` what `from` is where shapes were laid since `settle`: only there do they differ.
  void copy_laid(const planes& from, const planes& to) noexcept {
    for (int x = 0; x < width_; ++x) {
      auto& known = rows_[static_cast<std::size_t>(x)];
      for (const rows& run : known.laid) {
        to.column(x, height_).take(from.column(x, height_), run);
        known.changed.add(run);
      }
      known.laid = {};
    }
  }

  int width_ = 0, height_ = 0;
  std::uint32_t ground_ = 0;
  ground_line line_[most_lines]{};
  std::size_t lines_ = 0;
  raster::shape under_, over_;
  bool fresh_ = false; // the middle is another than at the last `draw`
  area changed_;
  // In the memory that `size` took.
  planes middle_, settled_;
  std::span<std::uint32_t> pixels_;
  std::span<column_rows> rows_;
};

} // namespace ink
