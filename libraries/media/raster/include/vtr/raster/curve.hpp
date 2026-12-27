// The smooth curve through given places: between two of them a cubic whose directions there are
// those of the neighbours. It goes through every place, and can go a little beyond them where they
// turn.
//
// Places are in pixels from a picture's top left corner, a pixel's middle at its index plus one
// half. Those of a curve must be numbers; one that is farther than `reach` from the corner is taken
// as that far. A place that is the same as the one before it does not count.
#pragma once

#include <algorithm>
#include <cstddef>
#include <span>

namespace vtr::raster {

// A place in a picture, or beside it.
struct place {
  float across = 0, down = 0;
  friend constexpr bool operator==(const place&, const place&) = default;
};
// Whether both are numbers, and not infinite.
[[nodiscard]] constexpr bool is_place(const place& at) noexcept {
  return __builtin_isfinite(at.across) && __builtin_isfinite(at.down);
}

// The farthest that a place is from the corner, across or down.
inline constexpr float reach = 1 << 17;
[[nodiscard]] constexpr place within_reach(const place& at) noexcept {
  return {std::clamp(at.across, -reach, reach), std::clamp(at.down, -reach, reach)};
}

// The curve through `through`, at least one place, which must outlive this.
class smooth {
public:
  explicit constexpr smooth(std::span<const place> through) noexcept : through_(through) {}

  // A place of the curve, and its direction there, of any length.
  struct step {
    place at, way;
  };
  // The curve between one place and the next, and its directions at both.
  struct piece {
    place from, to, leaves, arrives;

    // `part`, 0 to 1, of the way.
    [[nodiscard]] constexpr step at(float part) const noexcept {
      const auto on = [part](float p, float q, float s, float t) {
        const float c = 3 * (q - p) - 2 * s - t, d = 2 * (p - q) + s + t;
        return place{p + part * (s + part * (c + part * d)), s + part * (2 * c + part * 3 * d)};
      };
      const place x = on(from.across, to.across, leaves.across, arrives.across),
                  y = on(from.down, to.down, leaves.down, arrives.down);
      return {{x.across, y.across}, {x.down, y.down}};
    }
  };
  // The one that begins at the place `from`, not the last.
  [[nodiscard]] constexpr piece after(std::size_t from) const noexcept {
    return {taken(from), taken(from + 1), way_at(from), way_at(from + 1)};
  }
  [[nodiscard]] constexpr step at(std::size_t from, float part) const noexcept {
    return after(from).at(part);
  }

private:
  [[nodiscard]] constexpr place taken(std::size_t i) const noexcept {
    return within_reach(through_[i]);
  }
  // The nearest place onwards, or back, that is another one than this; `i` when there is none.
  [[nodiscard]] constexpr std::size_t beside(std::size_t i, bool onwards) const noexcept {
    for (std::size_t k = i; onwards ? k + 1 < through_.size() : k > 0;) {
      k = onwards ? k + 1 : k - 1;
      if (!(through_[k] == through_[i]))
        return k;
    }
    return i;
  }
  // At an end it is that of the parabola through the three places there.
  [[nodiscard]] constexpr place way_at(std::size_t i) const noexcept {
    const std::size_t before = beside(i, false), next = beside(i, true);
    if (before != i && next != i) {
      const place p = taken(before), q = taken(next);
      return {(q.across - p.across) / 2, (q.down - p.down) / 2};
    }
    const bool begins = before == i;
    const std::size_t second = begins ? next : before, third = beside(second, begins);
    const place a = taken(i), b = taken(second), c = taken(third);
    if (third == second)
      return begins ? place{b.across - a.across, b.down - a.down}
                    : place{a.across - b.across, a.down - b.down};
    const float sign = begins ? 0.5f : -0.5f;
    return {(4 * b.across - 3 * a.across - c.across) * sign,
            (4 * b.down - 3 * a.down - c.down) * sign};
  }
  std::span<const place> through_;
};

} // namespace vtr::raster
