// The text grid (decision 0108, item 26): a screen of character cells over a framebuffer
// the caller describes, a status line on top and a scrolling log under it, drawn in the
// vtr-8x16 font and the 16-colour palette.
//
// Geometry: at integer scale s = max(1, min(width / 1280, height / 720)) a cell is 8s by
// 16s pixels, and the grid is width / (8s) columns by height / (16s) rows, from the
// framebuffer's top-left pixel; the pixels right of and below the last cell stay the
// background colour. Row 0 is the status line; rows 1 on are the log.
//
// Text is UTF-8 from anyone (log messages carry peers' names and paths): every ill-formed
// sequence, control character and code point the font lacks is drawn as U+FFFD, and none
// can write outside the grid. A log line starts on a new row; a line longer than the row
// wraps onto the next rows, each indented by `wrap_indent` columns. When the log rows are
// full, a new row scrolls the log up by one: the rows are a ring in the cell storage, so
// a scroll moves the ring's head and copies nothing.
//
// Drawing is separate from writing: write, end_line and status change cells and mark
// their rows dirty; paint draws the dirty rows (every log row after a scroll) and nothing
// else. Painting only writes the framebuffer, never reads it (it may be write-combining or
// uncached, where reads are slow), and the caller decides how often it runs: a log sink
// coalesces many lines into one paint. A paint is made of passes (paint_pass), each
// drawing at most paint_pass_pixels pixels (pass_rows() rows, or before the first paint
// that many rows' pixel lines of background), so a caller on a shared core can yield
// between passes: how long one holds the core is bounded by the constant, not by the
// framebuffer's size. Between two passes the screen may show rows from both sides of a
// scroll; the next passes draw them over.
//
// Cells live in storage the caller gives (cells_needed(view) of them): the grid
// allocates nothing. One core: the grid is not safe to use from two at once, nor from an
// interrupt handler.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/text_grid/glyph.hpp>
#include <vtr/text_grid/pixel.hpp>

namespace vtr::text_grid {

// A character cell: its glyph and its colours (foreground in the low four bits, background
// in the high four, each a `color`).
struct cell {
  glyph_id glyph = 0;      // a space
  std::uint8_t colors = 0; // see pack
  friend constexpr bool operator==(const cell&, const cell&) = default;
};
// `attr` as a cell's colors byte.
[[nodiscard]] constexpr std::uint8_t pack(attribute attr) noexcept {
  return static_cast<std::uint8_t>(static_cast<unsigned>(attr.foreground) |
                                   (static_cast<unsigned>(attr.background) << 4));
}
// A cell's colors byte as an attribute.
[[nodiscard]] constexpr attribute unpack(std::uint8_t colors) noexcept {
  return {static_cast<color>(colors & 0x0fu), static_cast<color>(colors >> 4)};
}

// The grid a framebuffer holds: the scale and the cells across and down.
struct grid_layout {
  std::uint32_t scale = 0, columns = 0, rows = 0;
  friend constexpr bool operator==(const grid_layout&, const grid_layout&) = default;
};
// The smallest grid: a status line and one log row, wide enough for a wrapped row's
// indent and some text.
inline constexpr std::uint32_t min_columns = 8, min_rows = 2;
// The resolution the scale is counted in: a framebuffer s times this size in both
// directions draws each font pixel as s by s.
inline constexpr std::uint32_t scale_width = 1280, scale_height = 720;
// The most pixels one paint pass draws (but one row, when a row holds more): about 0.3 ms
// of stores at 32 bits a pixel to write-back RAM on the README's machine, at any
// framebuffer size.
inline constexpr std::size_t paint_pass_pixels = std::size_t{1} << 17;

// The layout of the grid over `view`; all zero if the view is not valid or holds fewer
// than min_columns by min_rows cells.
[[nodiscard]] constexpr grid_layout layout_for(const framebuffer_view& view) noexcept {
  if (!view.valid())
    return {};
  std::uint32_t s = view.width / scale_width;
  if (view.height / scale_height < s)
    s = view.height / scale_height;
  if (s == 0)
    s = 1;
  constexpr auto glyph_width = static_cast<std::uint32_t>(font_8x16::width);
  constexpr auto glyph_height = static_cast<std::uint32_t>(font_8x16::height);
  const std::uint32_t columns = view.width / (glyph_width * s);
  const std::uint32_t rows = view.height / (glyph_height * s);
  if (columns < min_columns || rows < min_rows)
    return {};
  return {s, columns, rows};
}
// The cells a grid over `view` needs (0 for a view it refuses).
[[nodiscard]] constexpr std::size_t cells_needed(const framebuffer_view& view) noexcept {
  const grid_layout g = layout_for(view);
  return std::size_t{g.columns} * g.rows;
}

// Why a grid was refused (thrown as vtr::invalid_argument with this detail).
enum class error : std::uint8_t {
  view_invalid = 1,  // framebuffer_view::valid() is false
  view_too_small,    // the view holds fewer than min_columns by min_rows cells
  storage_too_small, // fewer cells than cells_needed(view)
};
[[nodiscard]] constexpr const char* describe(error code) noexcept {
  switch (code) {
  case error::view_invalid:
    return "text_grid: the framebuffer view is not valid";
  case error::view_too_small:
    return "text_grid: the framebuffer holds too few cells for a grid";
  case error::storage_too_small:
    return "text_grid: fewer cells of storage than the grid needs";
  }
  return "text_grid: unknown error";
}
inline constexpr vtr::error_domain grid_error_domain{
    "text_grid",
    [](std::uint16_t detail) noexcept { return describe(static_cast<error>(detail)); }};
constexpr const vtr::error_domain& domain_of(error) noexcept { return grid_error_domain; }
constexpr vtr::errc to_errc(error) noexcept { return vtr::errc::invalid_argument; }

// What the grid has done since it was made. Each counter's comment says what adds to it.
struct grid_stats {
  std::uint64_t lines = 0;        // end_line calls
  std::uint64_t rows_started = 0; // log rows begun: one per line, plus one per wrap
  std::uint64_t wraps = 0;        // rows begun because a line was longer than a row
  std::uint64_t scrolls = 0;      // rows begun with the log full (the top row dropped)
  std::uint64_t replaced = 0;     // code points drawn as U+FFFD (ill-formed, controls, absent)
  std::uint64_t paints = 0;       // whole paints: passes that left nothing dirty
  std::uint64_t passes = 0;       // paint passes that drew anything (background or rows)
  std::uint64_t rows_painted = 0; // rows drawn by them
};

// The grid. Holds a copy of the view and a pointer to the storage, which must outlive it.
class grid {
public:
  // Columns a wrapped row is indented by.
  static constexpr std::uint32_t wrap_indent = 2;

  // A grid over `view` in `storage` (at least cells_needed(view) cells; the rest unused):
  // every cell blank (a space, attribute{}), nothing painted yet; the first paint fills
  // the whole view, the margins too, with the background.
  // Throws: `vtr::invalid_argument` (`error::view_invalid`, `error::view_too_small` or
  // `error::storage_too_small`).
  grid(const framebuffer_view& view, std::span<cell> storage);

  [[nodiscard]] const grid_layout& layout() const noexcept { return layout_; }
  [[nodiscard]] const framebuffer_view& view() const noexcept { return view_; }
  // Rows of the log: every row but the status line.
  [[nodiscard]] std::uint32_t log_rows() const noexcept { return layout_.rows - 1; }

  // Sets the status line to `text` in `attr`: cut at the last column (no wrap), the rest
  // of the row blank in `attr`. A newline, like any control but a tab, draws as U+FFFD; a
  // tab draws as a space.
  void status(std::string_view text, attribute attr) noexcept;
  // Appends `text` in `attr` to the current log line, starting the line's row first if
  // it has none yet. A newline in `text` ends the line (as end_line); a tab draws as a
  // space. A character past the last column begins a new row, indented by wrap_indent.
  // A UTF-8 sequence cut by the end of `text` draws as U+FFFD: give each call whole
  // characters.
  void write(std::string_view text, attribute attr) noexcept;
  // Ends the current log line; the next write starts a new row. Ending a line with no
  // text leaves a blank row.
  void end_line() noexcept;

  // Whether a paint would draw anything.
  [[nodiscard]] bool dirty() const noexcept { return !painted_ || dirty_first_ < dirty_end_; }
  // Draws the dirty rows into the framebuffer (the first paint: the whole view): passes
  // until nothing is dirty.
  void paint() noexcept;
  // Draws one pass (the header comment): before the first paint is done, the background
  // over the view's next pass_rows() rows of pixel lines (the margins included); then the
  // topmost pass_rows() dirty rows. Returns dirty(): whether another pass has work.
  bool paint_pass() noexcept;
  // Rows one pass draws: as many as paint_pass_pixels holds, at least one.
  [[nodiscard]] std::uint32_t pass_rows() const noexcept { return pass_rows_; }
  // Passes that draw the whole view once: every row, or before the first paint, the
  // background (whose lines include the margins below the last row).
  [[nodiscard]] std::uint32_t passes_per_screen() const noexcept {
    const std::uint32_t lines =
        pass_rows_ * static_cast<std::uint32_t>(font_8x16::height) * layout_.scale;
    return (view_.height + lines - 1) / lines;
  }
  // Whether the first paint (the background, then every row) is done.
  [[nodiscard]] bool painted() const noexcept { return painted_; }

  // The cell at screen row `row` (0: the status line), column `column`; both must be in
  // the layout.
  [[nodiscard]] cell at(std::uint32_t row, std::uint32_t column) const noexcept;
  [[nodiscard]] const grid_stats& stats() const noexcept { return stats_; }

private:
  [[nodiscard]] cell* screen_row(std::uint32_t row) noexcept;
  [[nodiscard]] const cell* screen_row(std::uint32_t row) const noexcept;
  void begin_row(std::uint32_t indent) noexcept;
  void put(glyph_id glyph, std::uint8_t colors) noexcept;
  void mark(std::uint32_t first, std::uint32_t end) noexcept;
  void fill_lines(std::uint32_t first, std::uint32_t end) noexcept;
  void paint_row(std::uint32_t row) noexcept;

  framebuffer_view view_;
  grid_layout layout_;
  cell* cells_; // layout_.rows rows of layout_.columns: the status line, then the log ring
  std::array<std::uint32_t, palette_size> pixels_{}; // the palette in the view's format
  std::uint32_t head_ = 0;      // the ring row shown at the top of the log; write moves it
  std::uint32_t used_ = 0;      // log rows begun so far, at most log_rows(); write grows it
  std::uint32_t column_ = 0;    // where the next character of the open line goes
  bool line_open_ = false;      // a line has a row: write began it, end_line closes it
  bool painted_ = false;        // paint has filled the view once
  std::uint32_t filled_ = 0;    // pixel lines the first paint's passes have filled so far
  std::uint32_t pass_rows_ = 1; // pass_rows(): set by the constructor
  std::uint32_t dirty_first_ = 0, dirty_end_ = 0; // screen rows to paint, [first, end)
  grid_stats stats_;
};

} // namespace vtr::text_grid
