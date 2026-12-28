// The zoned display's drawing (zoned_sink.hpp): the layout, the frame drawn once, and each
// paint's status bar, waterfall and zone rows, each redrawn only when what it shows changed
// (its signature: a hash of everything it draws) and presented by its rectangle alone.
#include <algorithm>
#include <cstring>
#include <vtr/canvas/detail/zoned_places.hpp>
#include <vtr/canvas/detail/zoned_waits.hpp>
#include <vtr/canvas/present.hpp>
#include <vtr/canvas/shapes.hpp>
#include <vtr/canvas/text.hpp>
#include <vtr/canvas/zoned_layout.hpp>
#include <vtr/canvas/zoned_sink.hpp>
#include <vtr/log/text.hpp>

namespace vtr::canvas {

namespace {
// FNV-1a over what a part draws, so a part is redrawn only when this changes.
struct signature {
  std::uint64_t value = 0xcbf29ce484222325u;
  void add(std::string_view bytes) noexcept {
    for (const char c : bytes)
      value = (value ^ static_cast<std::uint8_t>(c)) * 0x100000001b3u;
    value = (value ^ 0xffu) * 0x100000001b3u; // a separator, so ("ab", "c") != ("a", "bc")
  }
  void add(std::uint64_t number) noexcept {
    for (int i = 0; i < 8; ++i)
      value = (value ^ ((number >> (8 * i)) & 0xffu)) * 0x100000001b3u;
  }
};

// A number as text into `out`, the text written.
std::string_view number(std::span<char> out, std::uint64_t value) noexcept {
  log::buffer_out text(out);
  log::write_unsigned(text, value);
  return text.text();
}

// `label` as a row shows it, into `out`: each query parameter `key`'s (zoned_config's
// visitor_key: `you=` and its tag, whoever's) taken out with one separator, so `/a?you=t&b`
// reads `/a?b` and `/a?b&you=t` `/a?b`; the key elsewhere stays. The tag is a mark, never a
// path a reader is shown (row_view::you says whose it is).
std::string_view untagged(std::string_view label, std::string_view key,
                          char (&out)[label_bytes]) noexcept {
  std::size_t used = 0;
  const auto put = [&](std::string_view part) noexcept {
    std::memcpy(out + used, part.data(), part.size());
    used += part.size();
  };
  for (std::size_t at = label.find(key); at != std::string_view::npos; at = label.find(key)) {
    // What comes before the key as shown: a separator a parameter taken out before it left.
    put(label.substr(0, at));
    label.remove_prefix(at);
    const char before = used > 0 ? out[used - 1] : '\0';
    if (before != '?' && before != '&') {
      put(label.substr(0, 1));
      label.remove_prefix(1);
      continue;
    }
    // The parameter and one separator: the next one's when another follows, else its own.
    const std::size_t end = std::min(label.find_first_of(" &"), label.size());
    const bool more = end < label.size() && label[end] == '&';
    used -= more ? 0 : 1;
    label.remove_prefix(more ? end + 1 : end);
  }
  put(label);
  return {out, used};
}

// The activity ring's phases: one turn in 18 frames of frame_interval.
constexpr std::uint64_t ring_phases = 18;
// The places screen_text.py reads back (zoned_layout.hpp holds them for both).
using namespace layout;
// A lane's pitch at scale 1 for the sub-rows it draws (lane_slots' rule): an idle lane 18,
// its name's row 14 (the font's ink is in a glyph's rows 3 to 14, so its name still reads)
// over a thin track; one bar the usual 24; more a 10-pixel bar each with a pixel between
// and around, inside the track's 10 pixels of margin: 33, 44. Five idle lanes give up what
// two busy ones take. read_waterfall in tools/test-runner/screen_text.py finds the tracks
// from the pixels, so it follows any of these.
constexpr std::int32_t lane_pitch_for(std::int32_t sub_rows) noexcept {
  if (sub_rows == 0)
    return 18;
  if (sub_rows == 1)
    return 24;
  return 10 + 2 + sub_rows * 10 + (sub_rows - 1);
}
// How far a lane's height moves toward its target in a frame, at scale 1.
constexpr std::int32_t lane_step = 3;
// An ended bar's coverage over its track (a live bar's is whole, with a bright head): faint
// enough that a finished bar never reads as one in flight.
constexpr unsigned ended_bar_alpha = 56;

// A row's state column (draw_row), into `out` when it is made: the line's state, or while
// it is live and waits, its state and its wait with the time left at `now` in `cells` glyphs
// (detail::waiting_words); a live one ends in an ellipsis (it is going on), unless keep's
// cut gave it one.
template <class Line>
std::string_view state_words(const Line& entry, std::int32_t cells, time::instant now,
                             std::span<char> out) noexcept {
  std::string_view words{entry.text, entry.text_used};
  if (entry.state != line_state::live)
    return words;
  constexpr std::string_view ellipsis = "\xe2\x80\xa6";
  if (entry.wait_used != 0)
    words = detail::waiting_words(words, {entry.wait, entry.wait_used}, entry.deadline,
                                  entry.until - now, static_cast<std::size_t>(cells),
                                  out.first(out.size() - ellipsis.size()));
  if (words.ends_with(ellipsis))
    return words;
  log::buffer_out whole(out);
  whole.write(words); // in place when `words` is in `out` already
  whole.write(ellipsis);
  return whole.text();
}
} // namespace

namespace detail {

namespace {
// The scan code's square with its quiet zone, and the corner's height for it and its
// caption, at `scale`, for a code `modules` on a side.
constexpr std::int32_t code_square(std::int32_t modules, std::int32_t scale) noexcept {
  return (modules + 2 * code_quiet) * code_module * scale;
}
constexpr std::int32_t code_height(std::int32_t modules, std::int32_t scale) noexcept {
  return code_square(modules, scale) + (code_caption_gap + caption_height) * scale;
}
static_assert(code_square(qr::size_of(scan_max_version), 1) <= code_width,
              "the corner's width holds the largest code");
// A zone's body (its rows' column) in its area: below the header, inset at the sides and the
// foot (zoned_sink::lay_out_zone).
constexpr rect body_of(const rect& area, std::int32_t scale) noexcept {
  const std::int32_t top = area.top + (zone_header_top + zone_header_height) * scale;
  return {area.left + zone_inset * scale, top, area.width - 2 * zone_inset * scale,
          std::max<std::int32_t>(0, area.bottom() - zone_inset * scale - top)};
}
// The corner `width` wide at the bottom right of `room`: the code and its caption when they
// fit in its height, else the caption alone.
void corner_in(zoned_places& out, const rect& room, std::int32_t modules,
               std::int32_t scale) noexcept {
  const std::int32_t width = code_width * scale;
  const std::int32_t whole = code_height(modules, scale);
  out.code_whole = room.height >= whole;
  const std::int32_t height = out.code_whole ? whole : caption_height * scale;
  out.code = {room.right() - width, room.bottom() - height, width, height};
}
} // namespace

std::size_t glyphs(std::string_view text) noexcept {
  std::size_t n = 0;
  for (const char c : text)
    n += (static_cast<unsigned char>(c) & 0xc0u) == 0x80u ? 0 : 1;
  return n;
}

std::string_view waiting_words(std::string_view state, std::string_view wait, bool deadline,
                               time::duration left, std::size_t cells,
                               std::span<char> out) noexcept {
  char tail[wait_bytes + 24];
  log::buffer_out told(tail);
  told.write(wait);
  if (deadline && left >= time::milliseconds(1)) {
    told.write(", ");
    log::write_elapsed(told, left);
    told.write(" left");
  }
  const std::string_view waiting = told.text();
  log::buffer_out whole(out);
  if (!state.empty() && glyphs(state) + 3 + glyphs(waiting) + 1 <= cells) {
    whole.write(state);
    whole.write(" \xc2\xb7 "); // U+00B7, the font's middle dot
  }
  whole.write(waiting);
  return whole.text();
}

zoned_places place_zones(const zoned_config& config, std::int32_t wide, std::int32_t high,
                         std::int32_t code_modules) noexcept {
  zoned_places out;
  const std::int32_t scale =
      std::max<std::int32_t>(1, std::min(wide / scale_width, high / scale_height));
  out.scale = scale;
  const auto lanes = static_cast<std::int32_t>(config.lanes.size());
  out.waterfall_end = (status_height + caption_top + caption_height + caption_gap +
                       lanes * lane_pitch + waterfall_foot) *
                      scale;
  // The zones' rows share what is left by the weights of the zones that start them; the last
  // row takes the remainder. A row's zones split its width evenly, the last the remainder; on
  // a screen narrower than beside_min_width they split its height instead, each at full
  // width.
  const std::int32_t top = out.waterfall_end + zones_top * scale,
                     bottom = high - zones_bottom * scale, gap = zone_gap * scale;
  const auto count = static_cast<std::int32_t>(config.zones.size());
  std::int32_t weights = 0, rows_of_zones = 0;
  for (const zone_spec& z : config.zones)
    if (!z.beside) {
      weights += z.weight;
      ++rows_of_zones;
    }
  const std::int32_t space = std::max<std::int32_t>(0, bottom - top - (rows_of_zones - 1) * gap);
  const bool stacked = wide < beside_min_width * scale; // half a row: too few glyphs a label
  std::int32_t row_top = top, row_index = 0;
  for (std::int32_t first = 0; first < count;) {
    std::int32_t last = first + 1; // past the row's last zone
    while (last < count && config.zones[static_cast<std::size_t>(last)].beside)
      ++last;
    ++row_index;
    const bool last_row = row_index == rows_of_zones;
    const std::int32_t height =
        last_row ? bottom - row_top
                 : space * config.zones[static_cast<std::size_t>(first)].weight / weights;
    const std::int32_t across = last - first;
    std::int32_t row_width = wide - 2 * margin * scale;
    // The code's column, when the last row's zones are stacked: they stop short of it.
    const bool column = config.scan_code && last_row && stacked && across > 1;
    if (column) {
      corner_in(out, {margin * scale, row_top, row_width, height}, code_modules, scale);
      row_width -= code_width * scale;
    }
    for (std::int32_t i = first; i < last; ++i) {
      rect& area = out.zones[static_cast<std::size_t>(i)];
      if (stacked) {
        const std::int32_t each = (height - (across - 1) * gap) / across;
        const std::int32_t zone_top = row_top + (i - first) * (each + gap);
        area = {margin * scale, zone_top, row_width,
                i + 1 == last ? row_top + height - zone_top : each};
      } else {
        const std::int32_t each = (row_width - (across - 1) * gap) / across;
        const std::int32_t left = margin * scale + (i - first) * (each + gap);
        area = {left, row_top, i + 1 == last ? margin * scale + row_width - left : each, height};
      }
    }
    if (config.scan_code && last_row && !column) { // in the last zone's body, at its corner
      const auto zone = static_cast<std::size_t>(last - 1);
      corner_in(out, body_of(out.zones[zone], scale), code_modules, scale);
      out.code_on_panel = true;
    }
    row_top += height + gap;
    first = last;
  }
  return out;
}

} // namespace detail

void zoned_sink::lay_out() noexcept {
  const auto wide = static_cast<std::int32_t>(canvas_.width());
  const auto high = static_cast<std::int32_t>(canvas_.height());
  const std::int32_t modules = code_modules(nullptr); // the first paint's corner may grow it
  const detail::zoned_places places = detail::place_zones(config_, wide, high, modules);
  const std::int32_t scale = places.scale;
  layout_t& at = layout_;
  at.scale = scale;
  at.code_modules = modules;
  at.status = {0, 0, wide, status_height * scale};
  const std::int32_t lanes = static_cast<std::int32_t>(config_.lanes.size());
  at.lane_top =
      at.status.bottom() + caption_top * scale + caption_height * scale + caption_gap * scale;
  at.lane_pitch = lane_pitch * scale; // the usual: each lane's share of the waterfall's height
  at.waterfall = {0, at.status.bottom(), wide, places.waterfall_end - at.status.bottom()};
  at.code = places.code;
  at.code_whole = places.code_whole;
  at.code_on_panel = places.code_on_panel;
  const std::int32_t track_left = margin * scale + lane_names * scale;
  at.tracks = {track_left, at.lane_top, wide - margin * scale - lane_counts * scale - track_left,
               lanes * at.lane_pitch};
  at.row_height = row_height * scale;
  lane_shown_.fill(lane_pitch_for(0) * scale); // every lane idle until a bar comes
  status_columns_ = static_cast<std::uint32_t>(std::max<std::int32_t>(
      0, (wide - 2 * margin * scale - status_counts * scale) / (glyph_width * scale)));
  for (std::size_t z = 0; z < config_.zones.size(); ++z)
    lay_out_zone(z, places.zones[z]);
}

std::int32_t zoned_sink::code_modules(const scan_corner* corner) noexcept {
  const std::int32_t base = qr::size_of(scan_base_version);
  return corner != nullptr ? std::max<std::int32_t>(base, corner->shown().size()) : base;
}

void zoned_sink::lay_out_code(const scan_corner& corner) noexcept {
  const std::int32_t modules = code_modules(&corner);
  if (modules == layout_.code_modules)
    return;
  const detail::zoned_places places =
      detail::place_zones(config_, static_cast<std::int32_t>(canvas_.width()),
                          static_cast<std::int32_t>(canvas_.height()), modules);
  layout_.code_modules = modules;
  layout_.code = places.code;
  layout_.code_whole = places.code_whole;
  // Everything again over a new frame: the old corner's ground, the rows beside the new one.
  painted_ = false;
  changed_ = true;
  status_sig_ = 0;
  for (zone_rows_t& z : zones_) {
    z.sig.fill(0);
    z.header_sig = 0;
  }
}

void zoned_sink::lay_out_zone(std::size_t zone, const rect& area) noexcept {
  const std::int32_t scale = layout_.scale;
  zone_rows_t& z = zones_[zone];
  z.area = area;
  z.header = {z.area.left + zone_header_left * scale, z.area.top + zone_header_top * scale,
              z.area.width - 2 * zone_header_left * scale, zone_header_height * scale};
  z.body = detail::body_of(area, scale);
  z.rows = static_cast<std::uint32_t>(std::min<std::int32_t>(static_cast<std::int32_t>(zone_lines),
                                                             z.body.height / layout_.row_height));
  z.slot.fill(-1);
}

void zoned_sink::select_rows(std::size_t zone, std::array<std::int16_t, zone_lines>& slots,
                             std::array<bool, zone_lines>& pinned) const noexcept {
  const zone_rows_t& held = zones_[zone];
  // The zone's lines oldest first.
  std::array<std::int16_t, zone_lines> sorted{};
  std::size_t count = 0;
  for (std::size_t i = 0; i < zone_lines; ++i)
    if (held.lines[i].order != 0)
      sorted[count++] = static_cast<std::int16_t>(i);
  std::sort(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(count),
            [&](std::int16_t a, std::int16_t b) {
              return held.lines[static_cast<std::size_t>(a)].order <
                     held.lines[static_cast<std::size_t>(b)].order;
            });
  const std::size_t rows = held.rows;
  slots.fill(-1);
  pinned.fill(false);
  if (rows == 0)
    return;
  // The newest `recent` lines show, and live lines older than those are pinned below them:
  // grow the pinned count until the live lines the recent ones leave out fit (at most all
  // rows but one, so the newest line always shows).
  const auto live_before = [&](std::size_t end) {
    std::size_t live = 0;
    for (std::size_t i = 0; i < end; ++i)
      live += held.lines[static_cast<std::size_t>(sorted[i])].state == line_state::live ? 1 : 0;
    return live;
  };
  std::size_t pins = 0;
  for (;;) {
    const std::size_t recent = std::min(count, rows - pins);
    const std::size_t want = std::min(live_before(count - recent), rows - 1);
    if (want <= pins)
      break;
    pins = want;
  }
  const std::size_t recent = std::min(count, rows - pins);
  // Top to bottom: empty rows, the recent lines oldest first, then the pinned ones.
  std::size_t row = rows - recent - pins;
  for (std::size_t i = count - recent; i < count; ++i)
    slots[row++] = sorted[i];
  for (std::size_t i = 0; i < count - recent && row < rows; ++i)
    if (held.lines[static_cast<std::size_t>(sorted[i])].state == line_state::live) {
      pinned[row] = true;
      slots[row++] = sorted[i];
    }
}

void zoned_sink::present(const rect& area) noexcept {
  if (pending_used_ != 0) {
    rect& last = pending_[pending_used_ - 1u];
    if (last.left == area.left && last.width == area.width && last.bottom() == area.top) {
      last.height += area.height;
      return;
    }
  }
  if (pending_used_ == pending_.size())
    flush_presents();
  pending_[pending_used_++] = area;
}

void zoned_sink::flush_presents() noexcept {
  for (std::uint8_t i = 0; i < pending_used_; ++i) {
    stats_.pixels_presented += canvas::present(canvas_, pending_[i], screen_);
    ++stats_.copies;
  }
  pending_used_ = 0;
}

void zoned_sink::draw_frame(scan_corner* corner) noexcept {
  const zoned_palette& colors = config_.palette;
  const std::int32_t scale = layout_.scale;
  fill(canvas_, canvas_.bounds(), colors.ground);
  fill(canvas_, {0, layout_.status.bottom() - scale, layout_.status.width, scale}, colors.border);
  fill(canvas_, {0, layout_.waterfall.bottom() - scale, layout_.waterfall.width, scale},
       colors.border);
  // The waterfall's caption and lane names.
  char caption[48];
  log::buffer_out text(caption);
  text.write("OPERATIONS, LAST ");
  log::write_elapsed(text, config_.window);
  const std::int32_t caption_y = layout_.status.bottom() + caption_top * scale;
  draw_text(canvas_, margin * scale, caption_y, text.text(), colors.text_faint, scale);
  constexpr std::string_view note = "each bar runs from start to finish";
  draw_text(canvas_,
            layout_.waterfall.width - margin * scale -
                static_cast<std::int32_t>(text_width(note, scale)),
            caption_y, note, colors.text_faint, scale);
  if (corner != nullptr) // the corner drawn again over the frame's ground or its zone's band
    corner->redraw();
  // The zones' bands: an outline, then the band inside it. (The lanes' names move with their
  // lanes: draw_lane draws them.)
  for (std::size_t z = 0; z < config_.zones.size(); ++z) {
    fill_rounded(canvas_, zones_[z].area, 8 * scale, colors.border);
    fill_rounded(canvas_, zones_[z].area.grown(-scale), 7 * scale, colors.panel);
  }
  present(canvas_.bounds());
}

void zoned_sink::draw_status() noexcept {
  const zoned_palette& colors = config_.palette;
  const std::int32_t scale = layout_.scale;
  signature sig;
  sig.add({status_, status_used_});
  sig.add(in_flight());
  sig.add(served_);
  sig.add(busy_);
  if (sig.value == status_sig_)
    return;
  status_sig_ = sig.value;
  const rect area{0, 0, layout_.status.width, layout_.status.height - scale};
  fill(canvas_, area, colors.bar);
  const std::int32_t y = (area.height - glyph_height * scale) / 2;
  draw_text(canvas_, 20 * scale, y, {status_, status_used_}, colors.text, scale,
            static_cast<std::int32_t>(status_columns_) * glyph_width * scale);
  // At the right: "N in flight   M served", the numbers bright; with the busy share given,
  // "X% busy" between them.
  char flight[24], served[24], busy[24];
  const std::string_view a = number(flight, in_flight()), b = number(served, served_);
  const std::string_view c = busy_ == no_busy ? std::string_view{} : number(busy, busy_);
  constexpr std::string_view in = " in flight   ", share = "% busy   ", done = " served";
  std::int64_t width =
      text_width(a, scale) + text_width(in, scale) + text_width(b, scale) + text_width(done, scale);
  if (!c.empty())
    width += text_width(c, scale) + text_width(share, scale);
  std::int32_t x = area.width - margin * scale - static_cast<std::int32_t>(width);
  x = draw_text(canvas_, x, y, a, colors.text, scale);
  x = draw_text(canvas_, x, y, in, colors.text_faint, scale);
  if (!c.empty()) {
    x = draw_text(canvas_, x, y, c, colors.text, scale);
    x = draw_text(canvas_, x, y, share, colors.text_faint, scale);
  }
  x = draw_text(canvas_, x, y, b, colors.text, scale);
  draw_text(canvas_, x, y, done, colors.text_faint, scale);
  present(area);
}

void zoned_sink::draw_code(scan_corner* scan) noexcept {
  const rect& corner = layout_.code;
  if (corner.empty() || scan == nullptr || !scan->take_dirty())
    return;
  const qr::modules code = scan->shown();
  const zoned_palette& colors = config_.palette;
  const std::int32_t scale = layout_.scale;
  fill(canvas_, corner, layout_.code_on_panel ? colors.panel : colors.ground);
  // The code's square with its quiet zone, light (the palette's text), at the corner's top
  // right; its dark modules in the ground's colour; the caption under it, centred, cut to the
  // corner's width. A corner too short for the square holds the caption alone, where the
  // square's centre would be (the status bar shows the address).
  const std::int32_t module = code_module * scale;
  // The square the layout holds (scan_base_version's, or the shown code's when larger), the
  // code centred in it.
  const std::int32_t whole = (layout_.code_modules + 2 * code_quiet) * module;
  const std::int32_t left = corner.right() - whole;
  const std::int32_t top = corner.top;
  const std::int32_t caption_y = layout_.code_whole ? top + whole + code_caption_gap * scale : top;
  if (code.size() != 0 && layout_.code_whole) {
    const std::int32_t inset = (code_quiet + (layout_.code_modules - code.size()) / 2) * module;
    fill(canvas_, {left, top, whole, whole}, colors.text);
    for (int y = 0; y < code.size(); ++y)
      for (int x = 0; x < code.size(); ++x)
        if (code.dark(x, y))
          fill(canvas_, {left + inset + x * module, top + inset + y * module, module, module},
               colors.ground);
  }
  const std::string_view caption = scan->caption();
  const auto width =
      static_cast<std::int32_t>(std::min<std::int64_t>(text_width(caption, scale), corner.width));
  // Centred under the square, kept inside the corner.
  const std::int32_t caption_x = std::min(corner.right() - width, left + (whole - width) / 2);
  draw_text(canvas_, caption_x, caption_y, caption, colors.text_soft, scale, corner.width);
  present(corner);
}

bool zoned_sink::step_lanes(time::instant now) noexcept {
  const std::int32_t scale = layout_.scale;
  const time::instant from = now - config_.window;
  const std::size_t lanes = config_.lanes.size();
  // The sub-rows each lane's bars in the window use (ticks take none).
  std::array<std::int32_t, max_lanes> rows{};
  for (std::size_t lane = 0; lane < lanes; ++lane)
    for (const bar& b : bars_[lane])
      if (b.id != 0 && !b.tick && b.sub_row < lane_slots &&
          (b.state == line_state::live ? now : b.ended) >= from)
        rows[lane] = std::max<std::int32_t>(rows[lane], b.sub_row + 1);
  // Within the waterfall's height (every lane at the usual pitch), the busiest lane gives
  // up a sub-row until the targets fit; an idle lane keeps its name's row.
  const auto pitch_of = [&](std::int32_t sub_rows) { return lane_pitch_for(sub_rows) * scale; };
  const std::int32_t budget = static_cast<std::int32_t>(lanes) * layout_.lane_pitch;
  for (;;) {
    std::int32_t total = 0;
    std::size_t busiest = 0;
    for (std::size_t lane = 0; lane < lanes; ++lane) {
      total += pitch_of(rows[lane]);
      if (rows[lane] > rows[busiest])
        busiest = lane;
    }
    if (total <= budget || rows[busiest] <= 1)
      break;
    --rows[busiest];
  }
  // Shrinking lanes step first, then growing ones into what that left, so the lanes never
  // take more than the waterfall's height, even while they move.
  const std::int32_t step = lane_step * scale;
  std::int32_t used = 0;
  for (std::size_t lane = 0; lane < lanes; ++lane) {
    lane_rows_[lane] = static_cast<std::uint8_t>(rows[lane]);
    std::int32_t& shown = lane_shown_[lane];
    shown -= std::clamp<std::int32_t>(shown - pitch_of(rows[lane]), 0, step);
    used += shown;
  }
  bool moving = false;
  for (std::size_t lane = 0; lane < lanes; ++lane) {
    const std::int32_t target = pitch_of(rows[lane]);
    std::int32_t& shown = lane_shown_[lane];
    const std::int32_t grow =
        std::clamp<std::int32_t>(target - shown, 0, std::min(step, budget - used));
    shown += grow;
    used += grow;
    moving = moving || shown != target;
  }
  return moving;
}

bool zoned_sink::draw_waterfall(time::instant now) noexcept {
  const std::int32_t scale = layout_.scale;
  const bool moving = step_lanes(now);
  // The lanes' area, names included, drawn whole: a lane's height change moves the ones below.
  const rect area{20 * scale, layout_.lane_top, layout_.waterfall.width - 40 * scale,
                  static_cast<std::int32_t>(config_.lanes.size()) * layout_.lane_pitch};
  fill(canvas_, area, config_.palette.ground);
  bool shown = false;
  std::int32_t top = layout_.lane_top;
  for (std::size_t lane = 0; lane < config_.lanes.size(); ++lane) {
    shown = draw_lane(lane, top, now) || shown;
    top += lane_shown_[lane];
  }
  present(area);
  return shown || moving;
}

bool zoned_sink::draw_lane(std::size_t lane, std::int32_t top, time::instant now) noexcept {
  const zoned_palette& colors = config_.palette;
  const std::int32_t scale = layout_.scale;
  const rect& tracks = layout_.tracks;
  const time::instant from = now - config_.window;
  const double per_ns = static_cast<double>(tracks.width) / static_cast<double>(config_.window.ns);
  const auto x_of = [&](time::instant at) {
    return tracks.left + static_cast<std::int32_t>(static_cast<double>((at - from).ns) * per_ns);
  };
  // A lane of pitch P: its row P - 4 high, its track inside from 3 below the row's top, 10
  // shorter than P; mirrored in tools/test-runner/screen_text.py's read_waterfall.
  const std::int32_t pitch = lane_shown_[lane];
  const std::int32_t lane_row = pitch - 4 * scale;
  const std::int32_t text_top = top + (lane_row - glyph_height * scale) / 2;
  // The lane's name in its own colour; each bar and tick in its category's (kind).
  draw_text(canvas_, 20 * scale, text_top, config_.lanes[lane].name, config_.lanes[lane].ink, scale,
            48 * scale);
  const rect track{tracks.left, top + 3 * scale, tracks.width, pitch - 10 * scale};
  fill_rounded(canvas_, track, std::min(4 * scale, track.height / 2), colors.track);
  canvas_.set_clip(track);
  // The sub-rows step_lanes gave the lane, their bars sharing the track's height (a pixel
  // between and around) up to 10 pixels each: thinner while the lane grows; the bars past
  // those sub-rows are "+N".
  const std::int32_t drawn_rows = lane_rows_[lane];
  const std::int32_t bar_height =
      drawn_rows <= 1
          ? std::min(10 * scale, track.height - 4 * scale)
          : std::clamp((track.height - (drawn_rows + 1) * scale) / drawn_rows, scale, 10 * scale);
  const std::int32_t first_top = track.top + (drawn_rows <= 1 ? 2 : 1) * scale;
  // A live bar whose sub-row is not drawn takes a drawn row no live bar holds, and the ended
  // bars there go to "+N", so the lane never hides an operation in flight behind finished
  // ones: `held` marks the rows live bars hold, `given` those handed to a live bar without
  // one (the same rows, in the same order, in both loops).
  std::array<bool, lane_slots> held{}, given{};
  for (const bar& b : bars_[lane])
    if (b.id != 0 && !b.tick && b.state == line_state::live && b.sub_row < drawn_rows)
      held[b.sub_row] = true;
  std::int32_t free_row = 0;
  const auto next_free = [&]() noexcept {
    while (free_row < drawn_rows && held[static_cast<std::size_t>(free_row)])
      ++free_row;
    return free_row < drawn_rows ? free_row++ : drawn_rows;
  };
  for (const bar& b : bars_[lane])
    if (b.id != 0 && !b.tick && b.state == line_state::live && b.sub_row >= drawn_rows) {
      const std::int32_t row = next_free();
      if (row < drawn_rows)
        given[static_cast<std::size_t>(row)] = true;
    }
  free_row = 0;
  std::uint32_t live = 0, over = 0;
  bool shown = false;
  for (const bar& b : bars_[lane]) {
    if (b.id == 0)
      continue;
    const bool open = b.state == line_state::live;
    const time::instant end = open ? now : b.ended;
    if (end < from)
      continue;
    shown = true;
    const color ink = kind(lane, b.member).ink;
    if (b.tick) { // a one-shot event: a tick across the track at its time
      fill(canvas_, {x_of(b.started) - scale, track.top, 2 * scale, track.height}, ink);
      continue;
    }
    live += open ? 1 : 0;
    std::int32_t row = b.sub_row;
    if (open && row >= drawn_rows)
      row = next_free();
    else if (!open && row < drawn_rows && given[static_cast<std::size_t>(row)])
      row = drawn_rows; // its row went to a live bar
    if (row >= drawn_rows) {
      ++over;
      continue;
    }
    const time::instant begin = b.started < from ? from : b.started;
    // A bar is at least bar_min_width wide, so an operation of microseconds reads as a
    // rounded mark, not a hairline; one that ends at the window's right edge moves left to
    // stay whole.
    const std::int32_t width = std::max(x_of(end) - x_of(begin), bar_min_width * scale);
    const std::int32_t left = std::min(x_of(begin), track.right() - width);
    const rect shape{left, first_top + row * (bar_height + scale), width, bar_height};
    color fill_ink = ink;
    unsigned alpha = ended_bar_alpha;
    if (b.state == line_state::failed)
      fill_ink = colors.danger;
    else if (b.state == line_state::unknown)
      fill_ink = colors.warning;
    else if (b.state == line_state::cancelled)
      fill_ink = colors.text_faint;
    if (open) { // a live bar at full strength, with a glow while it has the track alone
      if (drawn_rows == 1)
        fill_rounded(canvas_, shape.grown(2 * scale), 7 * scale, ink, 60);
      alpha = 255;
    }
    fill_rounded(canvas_, shape, 5 * scale, fill_ink, alpha);
    // A live bar's head: a bright cap at its growing end, so a bar still going on reads
    // apart from one that ended, which its zone's lines no longer count.
    if (open)
      fill(canvas_,
           {shape.right() - 3 * scale, shape.top + scale, 2 * scale, shape.height - 2 * scale},
           colors.text);
  }
  blend(canvas_, {track.right() - 2 * scale, track.top, 2 * scale, track.height}, colors.text, 128);
  canvas_.reset_clip();
  // The bars with no sub-row drawn: "+N" on a badge of the track's colour over the lane's
  // row at the track's right end; its text ends glyph_width * scale before the end, where
  // tools/test-runner/screen_text.py's read_waterfall reads it: change both.
  if (over != 0) {
    char more[24];
    log::buffer_out text(more);
    text.write("+");
    log::write_unsigned(text, over);
    const auto width = static_cast<std::int32_t>(text_width(text.text(), scale));
    const std::int32_t text_left = track.right() - glyph_width * scale - width;
    fill_rounded(canvas_, {text_left - 2 * scale, top, width + 4 * scale, lane_row}, 4 * scale,
                 colors.track);
    draw_text(canvas_, text_left, text_top, text.text(), colors.text, scale);
  }
  if (live != 0) {
    char count[24];
    log::buffer_out text(count);
    log::write_unsigned(text, live);
    text.write(" live");
    const std::int32_t width = static_cast<std::int32_t>(text_width(text.text(), scale));
    draw_text(canvas_, layout_.waterfall.width - 20 * scale - width, text_top, text.text(),
              colors.text_soft, scale);
  }
  return shown;
}

void zoned_sink::draw_row(std::size_t zone, std::size_t row, const line* shown, bool pinned,
                          time::instant now) noexcept {
  const zoned_palette& colors = config_.palette;
  const std::int32_t scale = layout_.scale;
  zone_rows_t& held = zones_[zone];
  rect area{held.body.left,
            held.body.bottom() - static_cast<std::int32_t>(held.rows - row) * layout_.row_height,
            held.body.width, layout_.row_height};
  // A row beside the scan code's corner stops short of it; one above it keeps its width.
  if (!area.intersect(layout_.code).empty())
    area.width = std::max<std::int32_t>(0, layout_.code.left - area.left);
  char took[24];
  std::string_view elapsed;
  signature sig;
  const bool chained = shown != nullptr && in_chain(*shown);
  held.chain[row] = chained;
  const bool yours = shown != nullptr && visitors(*shown);
  held.you[row] = yours;
  // The columns' widths (below): a row narrower than short_start_width has the narrow state.
  const bool short_start = area.width < short_start_width * layout_.scale;
  std::string_view words; // the state column's (state_words), redrawn when it changes
  char shown_words[state_bytes + wait_bytes + 32];
  const bool waits = shown != nullptr && shown->state == line_state::live && shown->wait_used != 0;
  if (shown != nullptr) {
    const bool live = shown->state == line_state::live;
    words = state_words(*shown, short_start ? narrow_state_glyphs : wide_state_glyphs, now,
                        shown_words);
    if (shown->state != line_state::event) {
      log::buffer_out text(took);
      log::write_elapsed(text, (live ? now : shown->ended) - shown->started);
      elapsed = text.text();
    }
    sig.add(shown->order);
    sig.add(static_cast<std::uint64_t>(shown->state) | (pinned ? 0x100u : 0u) |
            (chained ? 0x200u : 0u) | (yours ? 0x400u : 0u));
    sig.add(words);
    sig.add(elapsed);
    if (live)
      sig.add((now - time::instant{}).ns / frame_interval.ns % ring_phases);
  }
  if (sig.value == held.sig[row])
    return;
  held.sig[row] = sig.value;
  ++stats_.rows_drawn;
  stats_.waits_drawn += waits ? 1 : 0;
  fill(canvas_, area, colors.panel);
  if (shown == nullptr) {
    present(area);
    return;
  }
  const lane_category lane = kind(shown->lane, shown->member);
  const line_state state = shown->state;
  if (state == line_state::live)
    fill_rounded(canvas_, area, 4 * scale, colors.live_row);
  // In the newest request's chain: a strip in its lane's colour at the row's left edge,
  // left of the mark's box (layout::chain_strip wide; screen_text.py reads it).
  if (chained)
    fill(canvas_, {area.left, area.top + 3 * scale, chain_strip * scale, area.height - 6 * scale},
         lane.ink);
  // The mark, in its box at the row's left.
  const std::int32_t box = mark_box * scale;
  const rect mark{area.left + 4 * scale, area.top + (area.height - box) / 2, box, box};
  const point centre{static_cast<float>(mark.left) + static_cast<float>(box) / 2,
                     static_cast<float>(mark.top) + static_cast<float>(box) / 2};
  const auto fs = static_cast<float>(scale);
  switch (state) {
  case line_state::live: {
    const auto phase = static_cast<float>((now - time::instant{}).ns / frame_interval.ns %
                                          static_cast<std::int64_t>(ring_phases)) /
                       static_cast<float>(ring_phases);
    ring(canvas_, centre, 5.2f * fs, 2 * fs, colors.border);
    arc(canvas_, centre, 5.2f * fs, 2 * fs, phase, 0.3f, lane.ink);
    break;
  }
  case line_state::done:
    check(canvas_, mark, 2 * fs, colors.success);
    break;
  case line_state::failed:
    cross(canvas_, mark, 2 * fs, colors.danger);
    break;
  case line_state::cancelled: {
    const point dash[] = {{centre.px - 3.5f * fs, centre.py}, {centre.px + 3.5f * fs, centre.py}};
    stroke(canvas_, dash, 2 * fs, colors.text_soft);
    break;
  }
  case line_state::unknown:
    draw_text(canvas_, mark.left + (box - glyph_width * scale) / 2,
              area.top + (area.height - glyph_height * scale) / 2, "?", colors.warning, scale);
    break;
  case line_state::event:
    ring(canvas_, centre, 1.25f * fs, 2.5f * fs, lane.ink);
    break;
  }
  // The columns: start time, category, label, state, duration. A row narrower than
  // narrow_row_width (zones side by side) has no start time and a narrower state, one
  // narrower than short_start_width its start to the second and the narrower state, so its
  // label keeps room; the columns' gaps are mirrored in tools/test-runner/screen_text.py's
  // read_zones: change both.
  const bool narrow = area.width < narrow_row_width * scale;
  const std::int32_t text_top = area.top + (area.height - glyph_height * scale) / 2;
  std::int32_t column = mark.right() + 10 * scale;
  if (!narrow) {
    std::string_view start{shown->start, shown->start_used};
    if (short_start)
      start = start.substr(0, start.find('.'));
    draw_text(canvas_, column, text_top, start, colors.text_faint, scale);
    column += (short_start ? short_start_glyphs : start_glyphs) * glyph_width * scale + 10 * scale;
  }
  draw_text(canvas_, column, text_top, lane.name, lane.ink, scale, 5 * glyph_width * scale);
  column += 5 * glyph_width * scale + 10 * scale;
  const std::int32_t duration_width = 8 * glyph_width * scale;
  const std::int32_t state_width =
      (short_start ? narrow_state_glyphs : wide_state_glyphs) * glyph_width * scale;
  const std::int32_t state_left =
      area.right() - 4 * scale - duration_width - 10 * scale - state_width;
  // An event has no state: its label (its whole message) takes the state's column too, up
  // to the duration's (screen_text.py's read_zones reads it so).
  const std::int32_t label_right = state == line_state::event
                                       ? area.right() - 4 * scale - duration_width - 10 * scale
                                       : state_left - 10 * scale;
  // The visitor's own: "you" in its lane's colour at the label column's end, the label cut
  // short of it (layout::you_glyphs; screen_text.py reads it so).
  // On the column's glyph cells, so the reader's cells find it.
  const std::int32_t cell = glyph_width * scale;
  const std::int32_t label_cells = (label_right - column) / cell;
  const std::int32_t you_cells = yours && label_cells > you_glyphs ? you_glyphs : 0;
  char label[label_bytes];
  std::string_view drawn{shown->label, shown->label_used};
  if (!config_.visitor_key.empty())
    drawn = untagged(drawn, config_.visitor_key, label);
  draw_text(canvas_, column, text_top, drawn, colors.text, scale, (label_cells - you_cells) * cell);
  if (you_cells != 0)
    draw_text(canvas_, column + (label_cells - you_cells + 1) * cell, text_top, "you", lane.ink,
              scale);
  color state_ink = colors.text_soft;
  if (state == line_state::live)
    state_ink = lane.ink;
  else if (state == line_state::failed)
    state_ink = colors.danger_text;
  else if (state == line_state::unknown)
    state_ink = colors.warning;
  draw_text(canvas_, state_left, text_top, words, state_ink, scale, state_width);
  const std::int32_t width = static_cast<std::int32_t>(text_width(elapsed, scale));
  draw_text(canvas_, area.right() - 4 * scale - width, text_top, elapsed,
            state == line_state::live ? colors.text : colors.text_faint, scale);
  present(area);
}

void zoned_sink::draw_zone(std::size_t zone, time::instant now) noexcept {
  const zoned_palette& colors = config_.palette;
  const std::int32_t scale = layout_.scale;
  zone_rows_t& z = zones_[zone];
  std::uint32_t live = 0;
  for (const line& entry : z.lines)
    live += entry.order != 0 && entry.state == line_state::live ? 1 : 0;
  signature sig;
  sig.add(live);
  if (sig.value != z.header_sig) {
    z.header_sig = sig.value;
    fill(canvas_, z.header, colors.panel);
    const std::int32_t y = z.header.top + (z.header.height - glyph_height * scale) / 2;
    const std::int32_t x =
        draw_text(canvas_, z.header.left, y, config_.zones[zone].name, colors.text, scale) +
        10 * scale;
    char summary[32];
    log::buffer_out text(summary);
    if (live == 0) {
      text.write("idle");
    } else {
      log::write_unsigned(text, live);
      text.write(" in progress");
    }
    draw_text(canvas_, x, y, text.text(), colors.text_faint, scale);
    present(z.header);
  }
  select_rows(zone, z.slot, z.pinned);
  for (std::size_t row = 0; row < z.rows; ++row)
    draw_row(zone, row, z.slot[row] < 0 ? nullptr : &z.lines[static_cast<std::size_t>(z.slot[row])],
             z.pinned[row], now);
}

bool zoned_sink::paint(time::instant now, scan_corner* corner) noexcept {
  if (!drawable_)
    return false;
  if (!config_.scan_code)
    corner = nullptr;
  const std::uint64_t rows_before = stats_.rows_drawn;
  const std::uint64_t pixels_before = stats_.pixels_presented;
  if (corner != nullptr)
    lay_out_code(*corner); // a larger code than the corner holds, or back to the usual one
  if (!painted_) {
    draw_frame(corner);
    painted_ = true;
  }
  draw_status();
  draw_code(corner);
  if (changed_ || bars_shown_)
    bars_shown_ = draw_waterfall(now);
  for (std::size_t z = 0; z < config_.zones.size(); ++z)
    draw_zone(z, now);
  flush_presents(); // the frame drawn whole: its parts reach the screen together
  changed_ = false;
  const bool drew = stats_.pixels_presented != pixels_before || stats_.rows_drawn != rows_before;
  ++(drew ? stats_.frames : stats_.still);
  return drew;
}

} // namespace vtr::canvas
