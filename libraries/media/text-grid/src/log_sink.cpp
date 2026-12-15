// text_grid::log_sink's line (include/vtr/text_grid/log_sink.hpp): a record drawn as the
// console draws it, part by part, each in its colour.
#include <cstddef>
#include <vtr/log/text.hpp>
#include <vtr/text_grid/log_sink.hpp>

namespace vtr::text_grid {
namespace {

// A log text output into the grid's open line, in one attribute.
class grid_out {
public:
  grid_out(grid& screen, attribute attr) noexcept : screen_(&screen), attr_(attr) {}
  void write(std::string_view piece) noexcept { screen_->write(piece, attr_); }
  void use(attribute attr) noexcept { attr_ = attr; }

private:
  grid* screen_;
  attribute attr_;
};

// The palette colour `index` (0 to 15) as a foreground on black.
constexpr attribute foreground(std::uint8_t index) noexcept {
  return {static_cast<color>(index & 15u), color::black};
}

} // namespace

void log_sink::write(const log::record& rec) noexcept {
  grid_out out(*screen_, attribute{});
  log::write_timestamp(out, rec.at, opts_.uptime_origin, utc_);
  out.write(" ");
  const char letter = log::level_letter(rec.lvl());
  out.use(foreground(log::level_color(rec.lvl())));
  out.write(std::string_view(&letter, 1));
  out.use(attribute{});
  out.write(" ");
  const std::string_view name = rec.cat().text();
  out.use(foreground(rec.cat().color));
  out.write(name);
  out.use(attribute{});
  for (std::size_t pad = name.size(); pad < log::category_columns; ++pad)
    out.write(" ");
  out.write(" ");
  if (rec.lvl() >= log::level::warning)
    out.use(foreground(log::level_color(rec.lvl())));
  log::write_message(out, rec);
  screen_->end_line();
  wake();
}

void log_sink::status(std::string_view text) noexcept {
  screen_->status(text, status_attribute);
  wake();
}

void log_sink::wake() noexcept {
  if (waker_ != nullptr)
    waker_->request_cancel();
}

} // namespace vtr::text_grid
