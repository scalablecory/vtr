// The text grid's cells: the status line, the log ring, wrapping and scrolling
// (grid.hpp). Painting is paint.cpp.
#include <vtr/core/panic.hpp>
#include <vtr/text_grid/grid.hpp>
#include <vtr/text_grid/utf8.hpp>

namespace vtr::text_grid {

namespace {
constexpr glyph_id space = glyph_index(U' ');

// The glyph for `cp` in log or status text: a tab is a space, every other control and
// anything the font lacks U+FFFD.
constexpr glyph_id glyph_for(char32_t cp) noexcept { return cp == U'\t' ? space : glyph_index(cp); }
} // namespace

grid::grid(const framebuffer_view& view, std::span<cell> storage)
    : view_(view), layout_(layout_for(view)), cells_(storage.data()) {
  if (!view.valid())
    vtr::raise<vtr::invalid_argument>(error::view_invalid);
  if (layout_.rows == 0)
    vtr::raise<vtr::invalid_argument>(error::view_too_small);
  if (storage.size() < cells_needed(view))
    vtr::raise<vtr::invalid_argument>(error::storage_too_small);
  for (std::size_t i = 0; i < palette_size; ++i)
    pixels_[i] = view.format.encode(palette[i]);
  const std::size_t row_pixels =
      std::size_t{view.width} * font_8x16::height * layout_.scale; // a row's pixel lines
  const std::size_t rows = paint_pass_pixels / row_pixels;
  pass_rows_ = rows == 0             ? 1
               : rows < layout_.rows ? static_cast<std::uint32_t>(rows)
                                     : layout_.rows;
  const cell blank{space, pack(attribute{})};
  for (std::size_t i = 0; i < cells_needed(view); ++i)
    cells_[i] = blank;
}

cell* grid::screen_row(std::uint32_t row) noexcept {
  if (row == 0)
    return cells_;
  const std::uint32_t ring = (head_ + row - 1) % log_rows();
  return cells_ + std::size_t{1 + ring} * layout_.columns;
}
const cell* grid::screen_row(std::uint32_t row) const noexcept {
  return const_cast<grid*>(this)->screen_row(row);
}

cell grid::at(std::uint32_t row, std::uint32_t column) const noexcept {
  VTR_ASSERT(row < layout_.rows && column < layout_.columns);
  return screen_row(row)[column];
}

void grid::mark(std::uint32_t first, std::uint32_t end) noexcept {
  if (dirty_first_ >= dirty_end_) {
    dirty_first_ = first;
    dirty_end_ = end;
    return;
  }
  if (first < dirty_first_)
    dirty_first_ = first;
  if (end > dirty_end_)
    dirty_end_ = end;
}

void grid::status(std::string_view text, attribute attr) noexcept {
  cell* row = screen_row(0);
  const std::uint8_t colors = pack(attr);
  std::uint32_t column = 0;
  while (!text.empty() && column < layout_.columns) {
    const decoded d = decode_utf8(text);
    text.remove_prefix(d.length);
    const glyph_id g = glyph_for(d.code_point);
    stats_.replaced += g == font_8x16::replacement ? 1 : 0;
    row[column++] = {g, colors};
  }
  for (; column < layout_.columns; ++column)
    row[column] = {space, colors};
  mark(0, 1);
}

// Starts the next log row: below the last if the log has room, else at the bottom with
// the top row dropped (the ring's head moves, so every log row moves up on the screen).
// The row is blank, with `indent` blank columns before the text.
void grid::begin_row(std::uint32_t indent) noexcept {
  std::uint32_t row = 0; // the new row's screen row
  if (used_ < log_rows()) {
    row = 1 + used_++;
    mark(row, row + 1);
  } else {
    head_ = (head_ + 1) % log_rows();
    row = layout_.rows - 1;
    ++stats_.scrolls;
    mark(1, layout_.rows);
  }
  ++stats_.rows_started;
  cell* cells = screen_row(row);
  const cell blank{space, pack(attribute{})};
  for (std::uint32_t c = 0; c < layout_.columns; ++c)
    cells[c] = blank;
  column_ = indent;
}

void grid::put(glyph_id glyph, std::uint8_t colors) noexcept {
  if (!line_open_) {
    begin_row(0);
    line_open_ = true;
  } else if (column_ >= layout_.columns) {
    begin_row(wrap_indent);
    ++stats_.wraps;
  }
  const std::uint32_t row = used_; // the screen row of the last row begun
  screen_row(row)[column_++] = {glyph, colors};
  mark(row, row + 1);
}

void grid::write(std::string_view text, attribute attr) noexcept {
  const std::uint8_t colors = pack(attr);
  while (!text.empty()) {
    const decoded d = decode_utf8(text);
    text.remove_prefix(d.length);
    if (d.code_point == U'\n') {
      end_line();
      continue;
    }
    const glyph_id g = glyph_for(d.code_point);
    stats_.replaced += g == font_8x16::replacement ? 1 : 0;
    put(g, colors);
  }
}

void grid::end_line() noexcept {
  if (!line_open_)
    begin_row(0); // an empty line: a blank row
  line_open_ = false;
  ++stats_.lines;
}

} // namespace vtr::text_grid
