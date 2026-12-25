#include "outline.hpp"

namespace studio {

void outline::read(color_field& field, screen narrower, screen of, double strength) noexcept {
  for (int y = 0; y < rows; ++y)
    for (int x = 0; x < columns; ++x) {
      // The last row of the field stands for its border.
      const int row = y * step < color_field::high ? y * step : color_field::high - 1;
      inside[y][x] = static_cast<float>(field.inside(narrower, of, strength, x * step, row));
    }
}

void outline::drop_scraps() noexcept {
  constexpr int fewest = 5;
  struct cell {
    short y, x;
  };
  static constinit cell island[rows * columns]{}; // too large for a small stack
  static constinit bool seen[rows][columns]{};
  for (auto& row : seen)
    for (bool& each : row)
      each = false;
  for (int y = 0; y < rows; ++y)
    for (int x = 0; x < columns; ++x) {
      if (seen[y][x])
        continue;
      const bool beyond = inside[y][x] < 0;
      int count = 0;
      const auto add = [&](int row, int column) {
        column = (column + columns) % columns;
        if (row < 0 || row >= rows || seen[row][column] || (inside[row][column] < 0) != beyond)
          return;
        seen[row][column] = true;
        island[count++] = {static_cast<short>(row), static_cast<short>(column)};
      };
      add(y, x);
      for (int i = 0; i < count; ++i) {
        const cell at = island[i];
        add(at.y - 1, at.x);
        add(at.y + 1, at.x);
        add(at.y, at.x - 1);
        add(at.y, at.x + 1);
      }
      if (count < fewest)
        for (int i = 0; i < count; ++i)
          inside[island[i].y][island[i].x] = beyond ? 1e-6f : -1e-6f; // to the other side
    }
}

// Marching squares: in each square of cells, a line between the sides that it crosses.
theme::bounded_text<32768> outline::path() const noexcept {
  theme::bounded_text<32768> out;
  for (int y = 0; y + 1 < rows; ++y)
    for (int x = 0; x < columns; ++x) {
      constexpr int corner[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
      double at[4];
      for (int i = 0; i < 4; ++i)
        at[i] = static_cast<double>(inside[y + corner[i][1]][(x + corner[i][0]) % columns]);
      int found = 0;
      for (int i = 0; i < 4; ++i) {
        const int next = (i + 1) % 4;
        if ((at[i] < 0) == (at[next] < 0))
          continue;
        const double part = at[i] / (at[i] - at[next]);
        out.add(found++ % 2 == 0 ? "M" : "L");
        out.add_decimal(step * (x + corner[i][0] + part * (corner[next][0] - corner[i][0])), 1);
        out.add(" ");
        out.add_decimal(step * (y + corner[i][1] + part * (corner[next][1] - corner[i][1])), 1);
      }
    }
  return out;
}

} // namespace studio
