// The text grid's painting (grid.hpp): dirty rows drawn into the framebuffer, write only.
// One instance of the drawing loop per pixel size, so the inner loop stores a constant
// number of bytes.
#include <bit>
#include <cstring>
#include <vtr/text_grid/grid.hpp>

namespace vtr::text_grid {

namespace {
// Stores the low `Bytes` bytes of `v` at `p`, least significant first.
template <unsigned Bytes>
void store(std::byte* p, std::uint32_t v) noexcept {
  if constexpr (std::endian::native == std::endian::little) {
    std::memcpy(p, &v, Bytes);
  } else {
    for (unsigned i = 0; i < Bytes; ++i)
      p[i] = static_cast<std::byte>(v >> (8 * i));
  }
}

// The `width` pixels of line `y` of `view` as `v`.
template <unsigned Bytes>
void fill_line(const framebuffer_view& view, std::uint32_t y, std::uint32_t v) noexcept {
  std::byte* p = view.base + std::size_t{y} * view.stride * Bytes;
  for (std::uint32_t x = 0; x < view.width; ++x, p += Bytes)
    store<Bytes>(p, v);
}

// Draws one row of cells whose top pixel line is `top`: each font row once per scale
// line, each font pixel `scale` pixels wide.
template <unsigned Bytes>
void draw_row(const framebuffer_view& view, const grid_layout& layout, const cell* cells,
              std::uint32_t top, const std::array<std::uint32_t, palette_size>& pixels) noexcept {
  const std::uint32_t scale = layout.scale;
  for (std::uint32_t gy = 0; gy < font_8x16::height; ++gy) {
    for (std::uint32_t sy = 0; sy < scale; ++sy) {
      const std::size_t y = std::size_t{top} + gy * scale + sy;
      std::byte* p = view.base + y * view.stride * Bytes;
      for (std::uint32_t c = 0; c < layout.columns; ++c) {
        const cell k = cells[c];
        const std::uint8_t bits = font_8x16::glyphs[k.glyph][gy];
        const std::uint32_t fg = pixels[k.colors & 0x0fu], bg = pixels[k.colors >> 4];
        for (unsigned bx = 0; bx < font_8x16::width; ++bx) {
          const std::uint32_t v = (bits & (0x80u >> bx)) != 0 ? fg : bg;
          for (std::uint32_t sx = 0; sx < scale; ++sx, p += Bytes)
            store<Bytes>(p, v);
        }
      }
    }
  }
}
} // namespace

void grid::fill_lines(std::uint32_t first, std::uint32_t end) noexcept {
  const std::uint32_t bg = pixels_[static_cast<std::size_t>(attribute{}.background)];
  for (std::uint32_t y = first; y < end; ++y) {
    switch (view_.format.bytes) {
    case 1:
      fill_line<1>(view_, y, bg);
      break;
    case 2:
      fill_line<2>(view_, y, bg);
      break;
    case 3:
      fill_line<3>(view_, y, bg);
      break;
    default:
      fill_line<4>(view_, y, bg);
      break;
    }
  }
}

void grid::paint_row(std::uint32_t row) noexcept {
  const cell* cells = screen_row(row);
  const std::uint32_t top = row * static_cast<std::uint32_t>(font_8x16::height) * layout_.scale;
  switch (view_.format.bytes) {
  case 1:
    draw_row<1>(view_, layout_, cells, top, pixels_);
    break;
  case 2:
    draw_row<2>(view_, layout_, cells, top, pixels_);
    break;
  case 3:
    draw_row<3>(view_, layout_, cells, top, pixels_);
    break;
  default:
    draw_row<4>(view_, layout_, cells, top, pixels_);
    break;
  }
}

bool grid::paint_pass() noexcept {
  if (!dirty())
    return false;
  ++stats_.passes;
  if (!painted_) {
    // The background first, a pass's worth of pixel lines at a time; then every row.
    const std::uint32_t lines =
        pass_rows_ * static_cast<std::uint32_t>(font_8x16::height) * layout_.scale;
    const std::uint32_t end = view_.height - filled_ < lines ? view_.height : filled_ + lines;
    fill_lines(filled_, end);
    filled_ = end;
    if (filled_ < view_.height)
      return true;
    painted_ = true;
    dirty_first_ = 0;
    dirty_end_ = layout_.rows;
    return true;
  }
  const std::uint32_t end =
      dirty_end_ - dirty_first_ < pass_rows_ ? dirty_end_ : dirty_first_ + pass_rows_;
  for (std::uint32_t r = dirty_first_; r < end; ++r)
    paint_row(r);
  stats_.rows_painted += end - dirty_first_;
  dirty_first_ = end;
  if (dirty_first_ < dirty_end_)
    return true;
  ++stats_.paints;
  dirty_first_ = dirty_end_ = 0;
  return false;
}

void grid::paint() noexcept {
  while (paint_pass()) {
  }
}

} // namespace vtr::text_grid
