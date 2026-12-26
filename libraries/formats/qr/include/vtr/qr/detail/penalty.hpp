// qr's penalty score of a masked symbol (ISO/IEC 18004:2015 7.8.3.1, Table 11), the lower
// the better:
//   N1 = 3: each run of five or more modules of one colour in a row or column scores 3, plus
//           one for each module past five;
//   N2 = 3: each 2 x 2 block of one colour scores 3 (blocks may overlap);
//   N3 = 40: each 1:1:3:1:1 pattern (dark, light, dark, light, dark) in a row or column with
//           a light area four times its unit wide before or after it scores 40, counted once
//           for each side that has one; the light area may lie in the quiet zone around the
//           symbol, which is light (5.3.8), and the pattern's unit may be more than one
//           module (the table states a ratio);
//   N4 = 10: dark modules making 50 +- (5 k) % to 50 +- (5 (k + 1)) % of the symbol score
//           10 k.
// The score is taken with the format information of the mask it scores drawn in (7.8.3:
// the mask is evaluated on the symbol as it will be).
//
// The score is taken over a grid: anything with size() and cell(k), the module at index k
// counted row by row from the top left (1 dark, 0 light). At run time that is the symbol's
// bits; in a constant expression a `plane`, a byte a module, whose reads cost the fewest of
// the statements Clang counts against its limit (-fconstexpr-steps, 1,048,576 by default).
// The loops have as few statements as they can for the same reason: the statements a
// module costs decide how large a fixed text may be (qr.hpp's `fixed`).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace vtr::qr::detail {

inline constexpr int penalty_n1 = 3;
inline constexpr int penalty_n2 = 3;
inline constexpr int penalty_n3 = 40;
inline constexpr int penalty_n4 = 10;

// The modules of a symbol of at most `MaxSize` modules a side, a byte each (1 dark), row by
// row from the top left: a grid, and set() as a symbol's, for draw_format. For constant
// evaluation only: at version 40 it is 31,329 bytes.
template <int MaxSize>
struct plane {
  std::array<std::uint8_t, static_cast<std::size_t>(MaxSize) * MaxSize> cells{};
  int side = 0;

  [[nodiscard]] constexpr int size() const noexcept { return side; }
  [[nodiscard]] constexpr unsigned cell(std::size_t at) const noexcept { return cells[at]; }
  constexpr void set(int x, int y, bool on) noexcept {
    cells[static_cast<std::size_t>(y * side + x)] = on ? 1 : 0;
  }
};

// `s`'s modules as a plane.
template <class Symbol>
constexpr plane<Symbol::max_size> unpack(const Symbol& s) noexcept {
  plane<Symbol::max_size> out;
  out.side = s.size();
  for (int y = 0; y < out.side; ++y)
    for (int x = 0; x < out.side; ++x)
      out.cells[static_cast<std::size_t>(y * out.side + x)] = s.dark(x, y) ? 1 : 0;
  return out;
}

// The last seven runs of a row or column, for rule 3, in a ring: run(0) the newest. The
// quiet zone before the line and after it counts as a light run of the symbol's size (at
// least the four times the unit the rule asks for, up to the unit of a pattern as wide as
// the symbol allows).
class run_history {
public:
  explicit constexpr run_history(int size) noexcept : size_(size) {}

  // A run of `length` ended; the first of a line takes the quiet zone before it.
  constexpr void push(int length) noexcept {
    head_ = (head_ + 6) % 7;
    runs_[head_] = length + (first_ ? size_ : 0);
    first_ = false;
  }
  [[nodiscard]] constexpr int run(std::size_t back) const noexcept {
    return runs_[(head_ + back) % 7];
  }
  // The patterns the last runs end with, where the newest is light: 1:1:3:1:1 in runs 1 to
  // 5, light at four times the unit after it (run 0) or before it (run 6).
  [[nodiscard]] constexpr int patterns() const noexcept {
    const int unit = run(1);
    return unit > 0 && run(2) == unit && run(3) == unit * 3 && run(4) == unit && run(5) == unit
               ? (run(0) >= unit * 4 && run(6) >= unit ? 1 : 0) +
                     (run(6) >= unit * 4 && run(0) >= unit ? 1 : 0)
               : 0;
  }
  // The line ends in `dark` after a run of `length`: that run, then the quiet zone after
  // the line; the patterns that ends.
  [[nodiscard]] constexpr int end(bool dark, int length) noexcept {
    if (dark) {
      push(length);
      length = 0;
    }
    push(length + size_);
    return patterns();
  }

private:
  int size_;             // the symbol's, the quiet zone's run
  bool first_ = true;    // no run pushed yet
  std::size_t head_ = 0; // runs_'s index of run(0)
  std::array<int, 7> runs_{};
};

// The score of one line of `g` under rules 1 and 3: its modules from index `first`,
// `stride` apart (1 along a row, the size down a column).
template <class Grid>
constexpr int line_penalty(const Grid& g, std::size_t first, std::size_t stride) noexcept {
  run_history history(g.size());
  int score = 0;
  unsigned colour = 0; // the quiet zone's before the line
  int run = 0;
  const std::size_t end = first + stride * static_cast<std::size_t>(g.size());
  for (std::size_t at = first; at != end; at += stride) {
    if (g.cell(at) == colour) {
      score += ++run == 5 ? penalty_n1 : run > 5 ? 1 : 0;
      continue;
    }
    history.push(run);
    score += colour == 0 ? history.patterns() * penalty_n3 : 0;
    colour = g.cell(at);
    run = 1;
  }
  return score + history.end(colour != 0, run) * penalty_n3;
}

// The score of row (`across`) or column `line` of `g` under rules 1 and 3.
template <class Grid>
constexpr int line_penalty(const Grid& g, int line, bool across) noexcept {
  const auto side = static_cast<std::size_t>(g.size());
  const auto at = static_cast<std::size_t>(line);
  return across ? line_penalty(g, at * side, 1) : line_penalty(g, at, side);
}

// The score of `g` (the header comment).
template <class Grid>
constexpr int penalty(const Grid& g) noexcept {
  const auto side = static_cast<std::size_t>(g.size());
  int score = 0;
  for (std::size_t line = 0; line < side; ++line)
    score += line_penalty(g, line * side, 1) + line_penalty(g, line, side);
  int dark = 0;
  for (std::size_t k = 0; k < side * side; ++k)
    dark += static_cast<int>(g.cell(k));
  // Rule 2 over the blocks whose top left is at k: four of one colour sum to 0 or 4.
  int one_colour = 0;
  for (std::size_t k = 0; k + side + 1 < side * side; ++k)
    one_colour += (k + 1) % side != 0 &&
                  ((g.cell(k) + g.cell(k + 1) + g.cell(k + side) + g.cell(k + side + 1)) & 3) == 0;
  // Rule 4: k, the whole 5 % steps by which the dark share is off a half (a symbol's count
  // of modules is odd, so never exactly half).
  const int total = g.size() * g.size();
  const int off = dark * 20 - total * 10;
  const int steps = ((off < 0 ? -off : off) + total - 1) / total - 1;
  return score + one_colour * penalty_n2 + steps * penalty_n4;
}

} // namespace vtr::qr::detail
