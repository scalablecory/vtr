// The display's log sink (decision 0108, item 26): `log` records drawn as lines of a text
// grid, and the task that paints the grid at most once per `paint_interval`.
//
// Each record is one log line, the same text and colours as the console's (vtr/log/ console.hpp):
// the time (UTC `HH:MM:SS.mmm` once set_utc_offset is given, on a marked_log_sink `~HH:MM:SS.cc`
// while set_approximate_utc_offset's is, uptime `+S.mmm` before, each as it was when the record was
// logged: log::line_clock), the level's letter in its level colour (log::level_color), the category
// padded to log::category_columns in the category's palette colour, and the message, in its level's
// colour for a warning or an error and in attribute{} otherwise; everything else is attribute{}
// (white on black). The palette indices are the console's SGR colours, so a coloured console line
// and its display line show the same colours (tools/test-runner/screen_text.py's console replay
// checks a screendump against the serial log that way). Field texts are escaped as the console
// escapes them; what the font lacks draws as U+FFFD (grid.hpp).
//
// The status line (row 0) is the host's: status(text) sets it in `status_attribute`.
//
// write and status only change cells (they run in the log's drain and the host's tasks);
// paint() draws. `paint` (below) is the task that does: it sleeps until a write or a status
// makes the grid dirty, or until the status is due (`status_period`, when it calls the
// host's status source), paints, and then waits `paint_interval` before it paints again, so
// a burst of records costs one paint per interval however many lines it holds.
//
// One core: the sink, its grid and the paint task run on one executor, and nothing here is
// safe from an interrupt handler. The sink allocates nothing; it keeps a pointer to the
// grid, which must outlive it.
#pragma once

#include <concepts>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/log/console.hpp>
#include <vtr/log/record.hpp>
#include <vtr/text_grid/grid.hpp>
#include <vtr/time/time.hpp>

namespace vtr::text_grid {

// The shortest time between two paints of the paint task.
inline constexpr time::duration paint_interval = time::milliseconds(50);
// How often the paint task asks its status source for the status line.
inline constexpr time::duration status_period = time::seconds(1);
// The status line's colours. Mirrored in tools/test-runner/screen_text.py (STATUS): change
// both.
inline constexpr attribute status_attribute{color::bright_white, color::blue};

// How a log sink prints: as console_options without the colour choice (always coloured).
struct log_sink_options {
  time::instant uptime_origin{}; // the instant printed as +0.000
};

// A writing log sink (log::writing_sink) that draws each record on a grid (the header
// comment).
class log_sink {
public:
  // `screen` must outlive the sink.
  log_sink(grid& screen, log_sink_options opts) noexcept : screen_(&screen), opts_(opts) {}
  log_sink(const log_sink&) = delete;
  log_sink& operator=(const log_sink&) = delete;

  // Writes `rec` as a line (the header comment).
  void write(const log::record& rec) noexcept;
  // Sets the status line to `text` in status_attribute.
  void status(std::string_view text) noexcept;

  // From `since` on, lines show UTC (as console_sink::set_utc_offset: a record logged
  // before `since` keeps the time before, log::line_clock).
  void set_utc_offset(time::duration utc_minus_monotonic, time::instant since) noexcept {
    clock_.set(utc_minus_monotonic, false, since);
  }
  // From `since` on, back to uptime.
  void clear_utc_offset(time::instant since) noexcept { clock_.set(std::nullopt, false, since); }

  [[nodiscard]] grid& screen() noexcept { return *screen_; }
  // Whether a paint would draw anything.
  [[nodiscard]] bool dirty() const noexcept { return screen_->dirty(); }
  // Draws the dirty rows (grid::paint).
  void paint() noexcept { screen_->paint(); }
  // Draws one pass of them (grid::paint_pass); whether more is left.
  bool paint_pass() noexcept { return screen_->paint_pass(); }
  // While the paint task sleeps with nothing to paint, a write or a status requests
  // cancellation of `src` (null: none). For the paint task only.
  void set_waker(io::cancel_source* src) noexcept { waker_ = src; }

protected:
  void wake() noexcept;

  grid* screen_;
  log_sink_options opts_;
  log::line_clock<false> clock_; // the lines' times; changed by the setters

private:
  io::cancel_source* waker_ = nullptr; // set by the paint task while it sleeps
};

// A log sink that can also draw an approximate UTC, `~HH:MM:SS.cc` (log::console_sink's
// `Marks`, log::write_approximate_timestamp): a host whose time may come from a real-time
// clock before NTP's takes this one, and a host that never has such a time takes
// log_sink and pays nothing for it. The paint task and a status source take it as its base.
class marked_log_sink : public log_sink {
public:
  using log_sink::log_sink;

  // Writes `rec` as a line, its time marked approximate while the offset is.
  void write(const log::record& rec) noexcept;

  // From `since` on, lines show UTC (as log_sink::set_utc_offset), not marked.
  void set_utc_offset(time::duration utc_minus_monotonic, time::instant since) noexcept {
    mark(false);
    log_sink::set_utc_offset(utc_minus_monotonic, since);
  }
  // From `since` on, lines show UTC marked approximate, until set_utc_offset or
  // clear_utc_offset.
  void set_approximate_utc_offset(time::duration utc_minus_monotonic,
                                  time::instant since) noexcept {
    mark(true);
    log_sink::set_utc_offset(utc_minus_monotonic, since);
  }
  // From `since` on, back to uptime.
  void clear_utc_offset(time::instant since) noexcept {
    mark(false);
    log_sink::clear_utc_offset(since);
  }

private:
  void mark(bool approximate) noexcept {
    approximate_before_ = approximate_;
    approximate_ = approximate;
  }

  // Whether the offset clock_ holds from its last change is approximate, and the one
  // before it; set with it (mark).
  bool approximate_ = false;
  bool approximate_before_ = false;
};

// What the paint task asks for the status line: `refresh(sink, now)` calls sink.status
// with the host's text (its address, uptime, counters). Called on the paint task's core.
template <class S>
concept status_source = requires(S& s, log_sink& sink, time::instant now) {
  { s.refresh(sink, now) } noexcept;
};

namespace detail {
// Registers the paint task's wake-up source with the sink for one sleep, and takes it back
// however the sleep ends.
class paint_waker {
public:
  paint_waker(log_sink& sink, io::cancel_source& src) noexcept : sink_(&sink) {
    sink.set_waker(&src);
  }
  paint_waker(const paint_waker&) = delete;
  paint_waker& operator=(const paint_waker&) = delete;
  ~paint_waker() { sink_->set_waker(nullptr); }

private:
  log_sink* sink_;
};
} // namespace detail

// What the paint task needs from its scheduler: sleeps, and a yield between passes.
template <class S>
concept paint_scheduler = io::timer_service<S> && requires(S& s) {
  { s.yield() } -> io::awaiter_of<void>;
};

// The paint task (the header comment): until `stop`, paints `sink` when it is dirty, at
// most once per paint_interval, and refreshes the status from `status` every
// status_period (the first time at once). A paint is grid passes with a yield after each
// one that leaves work, so the core runs its other tasks between passes; at most
// passes_per_screen() passes a paint, twice that for the first (its background, then its
// rows): rows a write marks while the paint yields are drawn in its remaining passes or at
// the next interval, so a log that scrolls without pause costs at most one screen's passes
// per interval. Run it as a detached task on the sink's core. Frames: one.
template <paint_scheduler Timers, status_source Status>
vtr::task<void> paint(log_sink& sink, Timers& timers, Status& status, io::cancel_token stop) {
  time::instant status_due = timers.now();
  while (!stop.requested()) {
    if (!sink.dirty() && timers.now() < status_due) {
      io::linked_cancel_source wake(stop);
      const detail::paint_waker guard(sink, wake.source());
      co_await io::pause_until(timers, status_due, wake.token());
      continue;
    }
    const time::instant now = timers.now();
    if (now >= status_due) {
      status.refresh(sink, now);
      status_due = now + status_period;
    }
    const std::uint32_t screen_passes = sink.screen().passes_per_screen();
    for (std::uint32_t passes = sink.screen().painted() ? screen_passes : 2 * screen_passes;
         passes > 0; --passes) {
      const bool more = sink.paint_pass();
      if (!more || stop.requested())
        break;
      co_await timers.yield();
    }
    co_await io::pause_until(timers, now + paint_interval, stop);
  }
}

} // namespace vtr::text_grid
