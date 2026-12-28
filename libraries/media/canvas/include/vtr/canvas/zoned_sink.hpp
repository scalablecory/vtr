// The zoned display (decision 0244's operations on a screen): a log sink that draws `log`'s
// operations as they live, on a canvas surface (surface.hpp) presented to a framebuffer
// (present.hpp). A host chooses it at compile time in place of text_grid's log_sink; a
// program that does not pays nothing for it.
//
// The screen, top to bottom: a status bar (the host's text at the left, the operations in flight
// and served at the right); a waterfall of the last `window` (4 s), a lane per subsystem (a lane is
// a log category, or several: lane_spec::categories), each operation a bar from its start to its
// end that grows while it is open; then zones, bands (full-width, or side by side in a row) each
// holding some categories' operations as lines that evolve: an activity ring while live, a check
// when done, a cross when failed, a dash when cancelled, a "?" when its end was lost, a dot for a
// one-shot event; its start time, category, label (the start's message), current state (the last
// progress's message, then the end's, less the label when the message starts with it, and a
// progress after the end added past a comma: a sent response's acknowledgment), and its duration,
// ticking while live; while a live operation waits (a wait record, decision 0244 A4), what it
// waits on after its state ("probe 2 of 3 · timer, 180 ms left", or the wait alone when both do
// not fit the state's column), its deadline counted down at each paint the row has anyway and
// gone once past ("timer"), the whole wait gone at its end. The newest lines fill a zone from
// its foot; a live line older than those is
// pinned at the foot until it ends, so nothing in flight scrolls away. With
// zoned_config::scan_code, a QR code at the bottom right of the last row of zones, the host's
// caption under it. Statuses differ in shape and lightness, never only in hue.
//
// A drop warning (log::kind::drops, decision 0244 item 9: a core's ring lost records)
// makes every open line and bar "unknown": its end may be among the lost records. An end
// that still comes ends it as usual.
//
// Painting: write and status change the model only (they run in the log's drain and the
// host's tasks); paint() draws what changed into the surface and presents only the
// rectangles it drew. A row is redrawn when what it shows changes (its text, its state, its
// ring's phase, its ticking duration), the waterfall while a bar is inside the window. The
// paint task (below) paints every `frame_interval` while something is live or a bar is in
// the window, and otherwise sleeps until a write or the status is due: a still screen costs
// nothing.
//
// One core, like text_grid's sink: the sink, its surface and the paint task run on one
// executor. The sink allocates nothing: it holds bounded line slots per zone and bar slots
// per lane (Limits in the README); the surface's pixels and the framebuffer are the caller's
// and must outlive it.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/canvas/surface.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/log/console.hpp>
#include <vtr/log/record.hpp>
#include <vtr/qr/qr.hpp>
#include <vtr/text_grid/pixel.hpp>
#include <vtr/time/time.hpp>

namespace vtr::canvas {

// The shortest time between two frames of the paint task while something moves.
inline constexpr time::duration frame_interval = time::milliseconds(50);
// How often the paint task asks its status source for the status bar's text.
inline constexpr time::duration zoned_status_period = time::seconds(1);

// The most lanes, zones, line slots a zone keeps, and bar slots a lane keeps.
inline constexpr std::size_t max_lanes = 8;
inline constexpr std::size_t max_zones = 4;
inline constexpr std::size_t zone_lines = 32;
inline constexpr std::size_t lane_bars = 48;
// The bytes a line keeps of its label and of its state; a longer text is cut at a
// character's boundary and ends in an ellipsis (U+2026) within them.
inline constexpr std::size_t label_bytes = 64;
inline constexpr std::size_t state_bytes = 48;
// The bytes a line keeps of what it waits on (a wait record's message, decision 0244 A4), cut
// so; its countdown is written at each paint, not kept.
inline constexpr std::size_t wait_bytes = 32;
// A waterfall bar's least width in pixels at scale 1, so a short operation is a mark.
inline constexpr std::int32_t bar_min_width = 8;
// The sub-rows a lane stacks overlapping bars in. A bar takes the lowest sub-row free when it
// starts (no bar there still live, nor ended within its least width), and keeps it; a
// one-shot event takes none and is a tick across the track. A lane is as tall as the
// sub-rows its bars in the window use (each bar 10 pixels thick at scale 1, up to twice the
// lane's usual height for lane_slots), an idle one shorter but for its name's row, within
// the waterfall's fixed height: when the busy lanes want more than it holds, the busiest
// give up sub-rows first. A lane's height moves toward its target a few pixels a frame. A
// bar with no sub-row drawn is counted in the lane's "+N" badge.
inline constexpr std::uint8_t lane_slots = 3;

// The colours the display draws with, 0xRRGGBB: the host's theme gives them (each a role
// of vtr::theme in hello-web).
struct zoned_palette {
  color ground = 0x0b0e13;      // behind everything
  color bar = 0x121722;         // the status bar
  color panel = 0x0f131b;       // a zone's band
  color track = 0x10151f;       // a lane's track in the waterfall
  color live_row = 0x141a26;    // a live line's row
  color border = 0x1e2533;      // rules between parts, a zone's outline, the ring's track
  color text = 0xf2f5f9;        // names, live durations, counts
  color text_soft = 0xa9b4c4;   // an ended line's state, the host's status text
  color text_faint = 0x8794a8;  // times, captions, ended durations
  color success = 0x5bd19a;     // a done line's check
  color danger = 0xff7a6b;      // a failed line's cross and bar
  color danger_text = 0xff9a8e; // a failed line's state
  color warning = 0xf5b26b;     // an unknown line's mark, state and bar
};

// One of the categories of a lane that shows several (lane_spec::categories): the log
// category, its name in the zones' rows (at most 5 characters fit), the colour of its bars,
// marks and rows, the zone its lines go to, and `served` as lane_spec's.
struct lane_category {
  std::uint16_t category = 0;
  std::string_view name;
  color ink = 0;
  std::uint8_t zone = 0;
  bool served = false;
};

// A lane: the log category whose operations it shows, its name (at most 6 characters
// fit), its colour, and the zone its lines go to. `served`: its done operations count as
// served in the status bar. With `categories` (1 to max_lane_categories of them) the lane
// shows those instead, each its bars and lines in its own colour and zone and its rows
// under its own name; the lane's own category, zone and served are then not read, and its
// name and colour are only its name's in the waterfall. Its "+N" and live count count the
// bars of all of them. A category in two lanes goes to the first.
struct lane_spec {
  std::uint16_t category = 0;
  std::string_view name;
  color ink = 0;
  std::uint8_t zone = 0;
  bool served = false;
  std::span<const lane_category> categories{};
};
// The most categories one lane shows (lane_spec::categories).
inline constexpr std::size_t max_lane_categories = 8;

// A zone: its name and its share of the height the zones take (its weight over the sum of
// the weights of the zones that start a row). With `beside` it sits right of the zone
// before it, in that zone's row, the row's width split evenly among them; its own weight is
// not used. The first zone cannot be beside another.
struct zone_spec {
  std::string_view name;
  std::uint8_t weight = 1;
  bool beside = false;
};

// What the display shows (static: the spans must outlive the sink). Records of a category
// no lane names are not drawn (the console shows them).
struct zoned_config {
  std::span<const lane_spec> lanes;
  std::span<const zone_spec> zones;
  zoned_palette palette{};
  time::duration window = time::seconds(4); // the waterfall's span
  time::instant uptime_origin{};            // printed as +0.000 before a UTC offset
  // A corner for a QR code that a phone scans and its caption (zoned_sink::scan_code),
  // layout::code_width wide, at the bottom right of the last row of zones: in the last zone's band
  // when it spans its row's height (zones side by side, or alone in their row), whose rows beside
  // it stop short of it and whose rows above it keep their width; else (zones stacked, on a screen
  // narrower than layout::beside_min_width) a column at the row's right, which its zones stop short
  // of. A row too short for the code holds its caption alone (Limits in the README).
  bool scan_code = false;
  // The newest request's chain marked: a strip in its lane's colour at the left of each row
  // whose operation is that request (the newest start in a `served` lane whose parent is
  // in none), its parents up to its root, or under it (row_view::chain).
  bool chain = false;
  // A visitor's own requests marked "you" at the end of their label: with a visitor_key
  // (`you=`), the visitor is the tag after it in the newest start in a `served` lane whose
  // label also holds visitor_stream (`/log?`: the stream a page opens once), and a row is
  // theirs when its label holds the key, the tag and then a space, `&` or its end
  // (row_view::you). A stream with a tag longer than visitor_tag_bytes, or none, leaves the
  // visitor as it was. A row's label is drawn without the key's query parameters, anybody's
  // (`/ntp?you=k3x9` reads `/ntp`): the tag is a mark, not part of the path a reader sees;
  // row_view::label keeps it. No visitor_key: off.
  std::string_view visitor_key{}, visitor_stream{};

  // Whether the config can be drawn: 1 to max_lanes lanes, 1 to max_zones zones (the first
  // not `beside`), each lane's zone, or each of its categories' zones, one of them, at most
  // max_lane_categories categories a lane, a window above zero; with scan_code, a last row
  // of zones that holds the code and its caption on a screen of layout::scale_width by
  // layout::scale_height (code_fits).
  [[nodiscard]] bool valid() const noexcept;
};

// The QR codes a zoned sink draws (zoned_config::scan_code): versions up to scan_max_version
// (3: `http://[` and any IPv6 address `]/` at level L), the corner laid out for one of
// scan_base_version (2: `http://` and any IPv4 address at level M) and growing to hold a
// larger one while it is shown. Drawn a layout::code_module square a module, dark on the
// palette's text colour, with its quiet zone.
inline constexpr int scan_base_version = 2;
inline constexpr int scan_max_version = 3;
// How many parents the chain (zoned_config::chain) follows from a line, so a cycle of ids
// (one reused while its old line is still shown) ends: more than a connection, its request
// and what the request starts take.
inline constexpr int chain_depth = 8;
// The longest visitor tag kept (zoned_config::visitor_key).
inline constexpr std::size_t visitor_tag_bytes = 16;
// The bytes of the code's caption kept; a longer one is cut with an ellipsis.
inline constexpr std::size_t code_caption_bytes = 48;

// The scan code's corner (zoned_config::scan_code): the code and the caption it shows, which
// the host keeps and gives each paint (zoned_sink::paint, canvas::paint), so that a sink
// holds none of it. One core: the host's calls and the sink's paint run on the
// sink's.
class scan_corner {
public:
  // The code to draw from now on: `code`'s modules (an empty view: the corner blank; one past
  // scan_max_version: likewise), whose symbol must stay as it is, and alive, until the next
  // call or the sink's end. The corner is drawn again.
  void code(qr::modules code) noexcept {
    code_ = code;
    dirty_ = true;
  }
  // The caption under the code (at most code_caption_bytes kept: a longer one is cut at a
  // character's boundary with an ellipsis); drawn again only when it differs.
  void caption(std::string_view text) noexcept;

  // For zoned_sink: the code to draw (empty when there is none, or it is too large), the
  // caption, and whether either changed since the sink last drew them (taken, and set
  // again by `redraw`).
  [[nodiscard]] qr::modules shown() const noexcept {
    return code_.size() <= qr::size_of(scan_max_version) ? code_ : qr::modules{};
  }
  [[nodiscard]] std::string_view caption() const noexcept { return {caption_, caption_used_}; }
  [[nodiscard]] bool dirty() const noexcept { return dirty_; }
  [[nodiscard]] bool take_dirty() noexcept { return std::exchange(dirty_, false); }
  void redraw() noexcept { dirty_ = true; }

private:
  qr::modules code_{};               // set by code
  char caption_[code_caption_bytes]; // set by caption
  std::uint8_t caption_used_ = 0;
  bool dirty_ = true; // a new code or caption, or a frame drawn over the corner
};

// What a line is in now.
enum class line_state : std::uint8_t {
  live,      // started, not ended
  done,      // ended as it should
  failed,    // ended in a failure
  cancelled, // ended by its cancellation
  unknown,   // its end may be among the records a ring dropped
  event,     // a one-shot record, not an operation
};

// Counters for the host and the tests: frames drawn, their pixels, what was refused.
struct zoned_stats {
  std::uint64_t frames = 0;           // paint() calls that drew anything
  std::uint64_t still = 0;            // paint() calls that found nothing to draw
  std::uint64_t rows_drawn = 0;       // zone rows redrawn
  std::uint64_t waits_drawn = 0;      // of them, rows drawn with what their operation waits on
  std::uint64_t pixels_presented = 0; // pixels copied to the framebuffer
  std::uint64_t copies = 0;           // rectangles copied (adjacent parts of a frame joined)
  std::uint64_t untracked = 0;        // operations started when every slot of a zone was live
  std::uint64_t orphans = 0;          // ends and progress of no line the sink holds
  std::uint64_t frame_ns_last = 0;    // the paint task's timing of its frames
  std::uint64_t frame_ns_max = 0;
  std::uint64_t frame_ns_total = 0;
};

// A writing log sink (log::writing_sink) that draws operations in zones (the header
// comment).
class zoned_sink {
public:
  // Over `canvas` (the back buffer, as large as the screen) presented to `screen` (its
  // pixel (x, y) at the framebuffer's (x, y)); both must outlive the sink, and `config`'s
  // spans too. An invalid config, or a surface under min_width by min_height, draws nothing.
  zoned_sink(surface canvas, text_grid::framebuffer_view screen,
             const zoned_config& config) noexcept;
  zoned_sink(const zoned_sink&) = delete;
  zoned_sink& operator=(const zoned_sink&) = delete;

  // The smallest surface the layout fits.
  static constexpr std::uint32_t min_width = 640;
  static constexpr std::uint32_t min_height = 400;

  // Takes `rec` into the model (the header comment).
  void write(const log::record& rec) noexcept;
  // Sets the status bar's text (its left part).
  void status(std::string_view text) noexcept;
  // Sets the share of the core's time spent outside its idle wait, as a percentage (at most
  // 100, a larger value taken as 100), drawn beside the operations in flight; a sink never
  // given one draws none (a host that cannot measure it shows nothing, never 0).
  void busy(std::uint8_t percent) noexcept;
  // From `since` on, start times show UTC, as log_sink::set_utc_offset.
  void set_utc_offset(time::duration utc_minus_monotonic, time::instant since) noexcept {
    clock_.set(utc_minus_monotonic, false, since);
  }
  // From `since` on, start times show UTC marked approximate (`~HH:MM:SS.cc`).
  void set_approximate_utc_offset(time::duration utc_minus_monotonic,
                                  time::instant since) noexcept {
    clock_.set(utc_minus_monotonic, true, since);
  }
  // From `since` on, back to uptime.
  void clear_utc_offset(time::instant since) noexcept { clock_.set(std::nullopt, false, since); }

  // Whether paint(now, corner) would draw anything: something changed (`corner` too, with
  // zoned_config::scan_code), or something moves.
  [[nodiscard]] bool dirty(const scan_corner* corner = nullptr) const noexcept {
    return changed_ || moving() || (config_.scan_code && corner != nullptr && corner->dirty());
  }
  // Whether something on the screen moves with time: a live line, or a bar in the window
  // of the last frame drawn.
  [[nodiscard]] bool moving() const noexcept { return live_ != 0 || bars_shown_; }
  // Draws what changed since the last paint as the screen is at `now` and presents it;
  // whether it drew anything. With zoned_config::scan_code, `corner`'s code and caption in
  // the corner as they change (null: the corner blank); without, `corner` is not read. The
  // host gives the same corner to every paint.
  bool paint(time::instant now, scan_corner* corner = nullptr) noexcept;
  // Records a frame's duration as the paint task timed it.
  void timed(time::duration took) noexcept;

  // The operations in flight (live lines and untracked ones) and the served count.
  [[nodiscard]] std::uint32_t in_flight() const noexcept { return live_ + untracked_live_; }
  [[nodiscard]] std::uint64_t served() const noexcept { return served_; }
  [[nodiscard]] const zoned_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] bool drawing() const noexcept { return drawable_; }
  // How many rows zone `zone` shows (0 for no such zone).
  [[nodiscard]] std::uint32_t zone_rows(std::size_t zone) const noexcept;
  // The columns of text the status bar's left part holds.
  [[nodiscard]] std::uint32_t status_columns() const noexcept { return status_columns_; }
  // Pixels per layout pixel: 1, or the whole number of times 1280 by 720 fits the screen.
  [[nodiscard]] std::int32_t scale() const noexcept { return layout_.scale; }

  // One shown row of a zone, as a test reads it: its line's id, state, texts and duration,
  // or an empty row (id 0). For tests and the screen reader's checks.
  struct row_view {
    std::uint32_t id = 0;
    line_state state = line_state::live;
    bool pinned = false;
    bool chain = false; // in the newest request's chain (zoned_config::chain)
    bool you = false;   // the visitor's own (zoned_config::visitor_key)
    std::string_view start, category, label, text;
    std::string_view wait; // what its live operation waits on (empty: nothing)
    bool deadline = false; // the wait has one: `until`, which the row counts down to
    time::instant until{};
  };
  // Row `row` (0 at the top) of zone `zone` as the last paint showed it.
  [[nodiscard]] row_view shown(std::size_t zone, std::size_t row) const noexcept;

  // While the paint task sleeps with nothing to paint, a write or a status requests
  // cancellation of `src` (null: none). For the paint task only.
  void set_waker(io::cancel_source* src) noexcept { waker_ = src; }

private:
  struct line {
    std::uint32_t id = 0;     // its operation's id; 0: a free slot
    std::uint32_t parent = 0; // its operation's parent's id (0: none, or an event)
    std::uint32_t order = 0;  // when it was made, in the sink's count of lines
    time::instant started{}, ended{};
    line_state state = line_state::live;
    std::uint8_t lane = 0;
    std::uint8_t member = 0; // its category in its lane's categories (0 in a lane of one)
    std::uint8_t label_used = 0, text_used = 0, start_used = 0;
    char label[label_bytes];
    char text[state_bytes]; // the current state: a progress's or the end's message
    char start[13];         // the start time as written (`HH:MM:SS.mmm`, `+S.mmm`, ...)
    // What the live operation waits on now (a wait record, decision 0244 A4), shown after
    // its state; wait_used 0: none. Set by a wait, cleared by its end (`waited`), by the
    // next progress and by the operation's end. `until`: its deadline when `deadline`.
    std::uint8_t wait_used = 0;
    bool deadline = false;
    char wait[wait_bytes];
    time::instant until{};
  };
  struct bar {
    std::uint32_t id = 0; // its operation's; 0: a free slot
    time::instant started{}, ended{};
    line_state state = line_state::live;
    std::uint8_t sub_row = 0; // its sub-row in the lane (begin's free_sub_row); lane_slots: none
    bool tick = false;        // a one-shot event's: a tick, in no sub-row
    std::uint8_t member = 0;  // its category in its lane's categories, whose colour it takes
  };
  // Where a category's records go: its lane (-1: none) and its place among the lane's
  // categories.
  struct lane_place {
    int lane = -1;
    std::uint8_t member = 0;
  };
  struct zone_rows_t {
    std::array<line, zone_lines> lines{};
    std::uint32_t rows = 0;                      // rows shown, from the layout
    std::array<std::uint64_t, zone_lines> sig{}; // each row's signature as last drawn
    std::array<std::int16_t, zone_lines> slot{}; // each row's line slot (-1: empty), last paint
    std::array<bool, zone_lines> pinned{};       // whether that row was pinned
    std::array<bool, zone_lines> chain{};        // whether it was marked in the chain
    std::array<bool, zone_lines> you{};          // whether it was marked the visitor's
    std::uint64_t header_sig = 0;
    rect area{}, header{}, body{};
  };
  struct layout_t {
    std::int32_t scale = 1;
    rect status{}, waterfall{}, tracks{};
    rect code{};                   // the scan code's corner (empty without scan_code)
    std::int32_t code_modules = 0; // the side of the code it is laid out for (lay_out)
    bool code_whole = false;       // the corner holds the code, not its caption alone
    bool code_on_panel = false;    // the corner is in a zone's band, not on the ground
    std::int32_t lane_top = 0, lane_pitch = 0;
    std::int32_t row_height = 0;
  };

  [[nodiscard]] lane_place lane_of(std::uint16_t category) const noexcept;
  // The category `member` of lane `lane`: one of its categories, or the lane's own fields.
  [[nodiscard]] lane_category kind(std::size_t lane, std::uint8_t member) const noexcept;
  line* find(std::uint32_t id) noexcept;
  [[nodiscard]] const line* find(std::uint32_t id) const noexcept;
  // Whether `entry` is in the newest request's chain (zoned_config::chain): it, a parent of
  // it, or under it, each step within chain_depth.
  [[nodiscard]] bool in_chain(const line& entry) const noexcept;
  // Whether `entry`'s label is the visitor's (zoned_config::visitor_key), and begin's taking
  // of a new visitor from a stream's start.
  [[nodiscard]] bool visitors(const line& entry) const noexcept;
  void take_visitor(std::string_view label) noexcept;
  bar* find_bar(std::size_t lane, std::uint32_t id) noexcept;
  [[nodiscard]] std::uint8_t free_sub_row(std::size_t lane, time::instant at,
                                          const bar& self) const noexcept;
  line* take(std::size_t zone) noexcept;
  void begin(const log::record& rec, lane_place where, line_state state) noexcept;
  void end(const log::record& rec, line_state state) noexcept;
  void lose_open(time::instant at) noexcept;
  void wake() noexcept;
  void lay_out() noexcept;
  void lay_out_zone(std::size_t zone, const rect& area) noexcept;
  // The side of the code the corner is to hold: scan_base_version's, or the shown code's when
  // larger; and the corner laid out again (and the frame drawn again) when that changed.
  [[nodiscard]] static std::int32_t code_modules(const scan_corner* corner) noexcept;
  void lay_out_code(const scan_corner& corner) noexcept;
  void select_rows(std::size_t zone, std::array<std::int16_t, zone_lines>& slots,
                   std::array<bool, zone_lines>& pinned) const noexcept;
  void draw_frame(scan_corner* corner) noexcept;
  void draw_status() noexcept;
  // The scan code's corner, when what it shows changed since it was last drawn.
  void draw_code(scan_corner* corner) noexcept;
  bool draw_waterfall(time::instant now) noexcept;
  // Moves each lane's shown height a step toward the one its bars in the window ask for
  // (zoned_draw.cpp: lane_slots' rule); true while one still moves.
  bool step_lanes(time::instant now) noexcept;
  // One lane at its shown height from `top`: its name, track, bars, ticks, "+N" and live
  // count; true when a bar or tick of it is in the window.
  bool draw_lane(std::size_t lane, std::int32_t top, time::instant now) noexcept;
  void draw_zone(std::size_t zone, time::instant now) noexcept;
  void draw_row(std::size_t zone, std::size_t row, const line* shown, bool pinned,
                time::instant now) noexcept;
  // Queues `area` of the canvas for the screen: a frame's parts are copied together when it
  // is drawn whole (flush_presents), so a screen read while a frame is drawn sees the last
  // frame's status and zones together, not this frame's count over the last one's rows.
  // Joined to the last queued when it continues it downward; past pending_rects queued,
  // those are copied first.
  void present(const rect& area) noexcept;
  // Copies the queued rectangles to the screen, in the order queued.
  void flush_presents() noexcept;

  static constexpr std::size_t pending_rects = 16;
  std::array<rect, pending_rects> pending_{}; // queued by present, copied by flush_presents
  std::uint8_t pending_used_ = 0;
  surface canvas_;
  text_grid::framebuffer_view screen_;
  zoned_config config_;
  bool drawable_ = false;
  layout_t layout_{};
  std::array<zone_rows_t, max_zones> zones_{};
  std::array<std::array<bar, lane_bars>, max_lanes> bars_{};
  std::array<std::uint8_t, max_lanes> next_bar_{};         // each lane's next slot to take
  std::array<std::uint16_t, max_lanes> lane_live_shown_{}; // live counts as last drawn
  // Each lane's height (its pitch, pixels) as last drawn, moved toward its target by
  // draw_waterfall; lay_out sets the usual one.
  std::array<std::int32_t, max_lanes> lane_shown_{};
  // Each lane's sub-rows drawn (step_lanes: those its bars use, less any the waterfall's
  // height could not hold).
  std::array<std::uint8_t, max_lanes> lane_rows_{};
  log::line_clock<true> clock_; // the start times; changed by the setters
  char status_[160];
  std::uint8_t status_used_ = 0;
  static constexpr std::uint8_t no_busy = 0xff;
  std::uint8_t busy_ = no_busy; // the busy share (busy()), or no_busy: never given
  std::uint32_t status_columns_ = 0;
  std::uint32_t lines_made_ = 0;     // every line made, for their order
  std::uint32_t live_ = 0;           // lines live now
  std::uint32_t untracked_live_ = 0; // operations started with no slot, not yet ended
  std::uint32_t chain_root_ = 0;     // with chain: the newest request's id (begin sets it)
  char visitor_[visitor_tag_bytes];  // with visitor_key: the visitor's tag (take_visitor)
  std::uint8_t visitor_used_ = 0;    // its bytes; 0: no visitor
  std::uint64_t served_ = 0;
  std::uint64_t status_sig_ = 0; // the status bar as last drawn
  bool changed_ = true;          // something to draw: set by the model, cleared by paint
  bool painted_ = false;         // the frame (backgrounds, labels) is drawn
  bool bars_shown_ = false;      // the last frame showed a bar in the window
  zoned_stats stats_{};
  io::cancel_source* waker_ = nullptr; // set by the paint task while it sleeps
};

// What the paint task asks for the status bar: `refresh(sink, now)` calls sink.status with
// the host's text. Called on the paint task's core.
template <class S>
concept zoned_status_source = requires(S& s, zoned_sink& sink, time::instant now) {
  { s.refresh(sink, now) } noexcept;
};

// What the paint task needs from its scheduler: sleeps.
template <class S>
concept frame_scheduler = io::timer_service<S>;

namespace detail {
// Registers the paint task's wake-up source with the sink for one sleep, and takes it back
// however the sleep ends.
class frame_waker {
public:
  frame_waker(zoned_sink& sink, io::cancel_source& src) noexcept : sink_(&sink) {
    sink.set_waker(&src);
  }
  frame_waker(const frame_waker&) = delete;
  frame_waker& operator=(const frame_waker&) = delete;
  ~frame_waker() { sink_->set_waker(nullptr); }

private:
  zoned_sink* sink_;
};
} // namespace detail

// The paint task (the header comment): until `stop`, paints `sink` when it is dirty, at
// most once per frame_interval, times each frame (zoned_sink::timed), and refreshes the
// status from `status` every zoned_status_period (the first time at once). With nothing
// moving and nothing changed it sleeps until a write, a status or the next refresh. With
// zoned_config::scan_code it draws `corner` (zoned_sink::paint), which must outlive the task.
// Run it as a detached task on the sink's core. Frames: one.
template <frame_scheduler Timers, zoned_status_source Status>
vtr::task<void> paint(zoned_sink& sink, Timers& timers, Status& status, io::cancel_token stop,
                      scan_corner* corner = nullptr) {
  time::instant status_due = timers.now();
  while (!stop.requested()) {
    if (!sink.dirty(corner) && timers.now() < status_due) {
      io::linked_cancel_source wake(stop);
      const detail::frame_waker guard(sink, wake.source());
      co_await io::pause_until(timers, status_due, wake.token());
      continue;
    }
    const time::instant now = timers.now();
    if (now >= status_due) {
      status.refresh(sink, now);
      status_due = now + zoned_status_period;
    }
    if (sink.paint(now, corner))
      sink.timed(timers.now() - now);
    co_await io::pause_until(timers, now + frame_interval, stop);
  }
}

} // namespace vtr::canvas
