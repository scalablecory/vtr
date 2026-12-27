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

// `rec` as a line on `screen`, its time written by `stamp(out)`.
template <class Stamp>
void draw(grid& screen, const log::record& rec, const Stamp& stamp) noexcept {
  grid_out out(screen, attribute{});
  stamp(out);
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
  // An operation's mark, id and elapsed time, as log::console_sink writes them (decision
  // 0244 item 10): mirrored in libraries/core/log/include/vtr/log/console.hpp, change both.
  const log::kind k = rec.kind();
  if (log::of_operation(k)) {
    out.use(foreground(log::kind_color(k)));
    out.write(log::operation_marker(k));
    out.use(attribute{});
    out.write(" #");
    log::write_unsigned(out, rec.op_id());
    out.write(" ");
    if (log::ends_operation(k)) {
      out.write("(");
      log::write_elapsed(out, rec.at - rec.started());
      out.write(") ");
    }
  }
  if (rec.lvl() >= log::level::warning)
    out.use(foreground(log::level_color(rec.lvl())));
  log::write_message(out, rec);
  if (k == log::kind::start && rec.parent() != 0) {
    out.use(attribute{});
    out.write(" (in #");
    log::write_unsigned(out, rec.parent());
    out.write(")");
  }
  screen.end_line();
}

} // namespace

void log_sink::write(const log::record& rec) noexcept {
  // A status or an aside: no line of its own, as on the console (log::site::quiet, aside).
  if (rec.where->quiet || rec.where->aside)
    return;
  draw(*screen_, rec, [&](grid_out& out) { clock_.write(out, rec.at, opts_.uptime_origin); });
  wake();
}

void marked_log_sink::write(const log::record& rec) noexcept {
  if (rec.where->quiet || rec.where->aside)
    return;
  draw(*screen_, rec, [&](grid_out& out) {
    // The offset and its mark as they were when the record was logged (log::line_clock).
    const std::optional<time::duration>& utc = clock_.utc_at(rec.at);
    const bool approximate = clock_.after_change(rec.at) ? approximate_ : approximate_before_;
    if (approximate && utc)
      log::write_approximate_timestamp(out, rec.at, *utc);
    else
      log::write_timestamp(out, rec.at, opts_.uptime_origin, utc);
  });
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
