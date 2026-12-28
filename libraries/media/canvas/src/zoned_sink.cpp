// The zoned display's model (zoned_sink.hpp): records into lines and bars, the drop
// warning, and the counts. Drawing is in zoned_draw.cpp.
#include <algorithm>
#include <cstring>
#include <string_view>
#include <vtr/canvas/detail/zoned_places.hpp>
#include <vtr/canvas/zoned_layout.hpp>
#include <vtr/canvas/zoned_sink.hpp>
#include <vtr/log/text.hpp>

namespace vtr::canvas {

namespace {
constexpr std::string_view ellipsis = "\xe2\x80\xa6"; // U+2026 in UTF-8

// Copies `text` into `out`; the bytes used. A text longer than `out` keeps what fits before
// an ellipsis, cut where no UTF-8 continuation byte follows, then the ellipsis.
template <std::size_t N>
std::uint8_t keep(char (&out)[N], std::string_view text) noexcept {
  static_assert(N > ellipsis.size() && N <= 255);
  if (text.size() <= N) {
    std::memcpy(out, text.data(), text.size());
    return static_cast<std::uint8_t>(text.size());
  }
  std::size_t n = N - ellipsis.size();
  while (n > 0 && (static_cast<unsigned char>(text[n]) & 0xc0u) == 0x80u)
    --n;
  std::memcpy(out, text.data(), n);
  std::memcpy(out + n, ellipsis.data(), ellipsis.size());
  return static_cast<std::uint8_t>(n + ellipsis.size());
}
// The longest message a line formats before keep cuts it: a label's and a state's together.
constexpr std::size_t message_bytes = label_bytes + state_bytes;
// `rec`'s message with its fields, into `out` (keep: cut with an ellipsis); the bytes used.
template <std::size_t N>
std::uint8_t message_into(char (&out)[N], const log::record& rec) noexcept {
  char whole[message_bytes];
  return keep(out, log::format_message(rec, whole));
}
// `rec`'s message as `entry`'s state: what it adds to the label when it starts with the
// whole label (an end that repeats its request line shows its status; a label keep cut,
// less its ellipsis), less a colon after it ("A name: no records" shows "no records"), else
// all of it.
template <class Line>
void state_into(Line& entry, const log::record& rec) noexcept {
  char whole[message_bytes];
  std::string_view text = log::format_message(rec, whole);
  std::string_view label{entry.label, entry.label_used};
  if (label.ends_with(ellipsis))
    label.remove_suffix(ellipsis.size());
  if (!label.empty() && text.size() > label.size() && text.starts_with(label)) {
    text.remove_prefix(label.size());
    if (text.starts_with(':'))
      text.remove_prefix(1);
    while (!text.empty() && text.front() == ' ')
      text.remove_prefix(1);
  }
  entry.text_used = keep(entry.text, text);
  entry.wait_used = 0; // a new state, or the end: the operation is no longer waiting
}
// A wait record (decision 0244 A4) into `entry`: its message as what the operation waits on,
// and its deadline (the record's instant plus the time left it carries); its end clears it.
template <class Line>
void wait_into(Line& entry, const log::record& rec) noexcept {
  if (rec.where->wait == log::wait_mark::over) {
    entry.wait_used = 0;
    return;
  }
  char whole[message_bytes];
  entry.wait_used = keep(entry.wait, log::format_message(rec, whole));
  entry.deadline = rec.where->wait == log::wait_mark::until;
  entry.until = entry.deadline ? rec.at + rec.wait_left() : time::instant{};
}
// `rec`'s message after `entry`'s state, past a comma: a progress after its end (a sent
// response's acknowledgment, "200, acked at 82.000 ms"), cut by keep when it does not fit.
template <class Line>
void append_into(Line& entry, const log::record& rec) noexcept {
  char whole[state_bytes + message_bytes];
  std::size_t used = entry.text_used;
  std::memcpy(whole, entry.text, used);
  if (used != 0) {
    std::memcpy(whole + used, ", ", 2);
    used += 2;
  }
  char message[message_bytes];
  const std::string_view text = log::format_message(rec, message);
  const std::size_t n = std::min(text.size(), sizeof whole - used);
  std::memcpy(whole + used, text.data(), n);
  entry.text_used = keep(entry.text, std::string_view(whole, used + n));
}
} // namespace

bool zoned_config::valid() const noexcept {
  if (lanes.empty() || lanes.size() > max_lanes || zones.empty() || zones.size() > max_zones ||
      window.ns <= 0)
    return false;
  for (const lane_spec& lane : lanes) {
    if (lane.categories.size() > max_lane_categories)
      return false;
    if (lane.categories.empty() && lane.zone >= zones.size())
      return false;
    for (const lane_category& member : lane.categories)
      if (member.zone >= zones.size())
        return false;
  }
  for (const zone_spec& zone : zones)
    if (zone.weight == 0)
      return false;
  if (zones.front().beside)
    return false;
  return !scan_code || detail::code_fits(*this, layout::scale_width, layout::scale_height);
}

void scan_corner::caption(std::string_view text) noexcept {
  char kept[code_caption_bytes];
  const std::uint8_t used = keep(kept, text);
  if (used == caption_used_ && std::memcmp(kept, caption_, used) == 0)
    return; // given again each second: nothing to draw
  std::memcpy(caption_, kept, used);
  caption_used_ = used;
  dirty_ = true;
}

zoned_sink::zoned_sink(surface canvas, text_grid::framebuffer_view screen,
                       const zoned_config& config) noexcept
    : canvas_(canvas), screen_(screen), config_(config) {
  drawable_ = config_.valid() && canvas_.width() >= min_width && canvas_.height() >= min_height;
  if (drawable_)
    lay_out();
}

zoned_sink::lane_place zoned_sink::lane_of(std::uint16_t category) const noexcept {
  for (std::size_t i = 0; i < config_.lanes.size(); ++i) {
    const lane_spec& lane = config_.lanes[i];
    if (lane.categories.empty()) {
      if (lane.category == category)
        return {.lane = static_cast<int>(i)};
      continue;
    }
    for (std::size_t m = 0; m < lane.categories.size(); ++m)
      if (lane.categories[m].category == category)
        return {.lane = static_cast<int>(i), .member = static_cast<std::uint8_t>(m)};
  }
  return {};
}

lane_category zoned_sink::kind(std::size_t lane, std::uint8_t member) const noexcept {
  const lane_spec& spec = config_.lanes[lane];
  if (!spec.categories.empty())
    return spec.categories[member];
  return {.category = spec.category,
          .name = spec.name,
          .ink = spec.ink,
          .zone = spec.zone,
          .served = spec.served};
}

const zoned_sink::line* zoned_sink::find(std::uint32_t id) const noexcept {
  if (id == 0)
    return nullptr;
  for (std::size_t z = 0; z < config_.zones.size(); ++z)
    for (const line& entry : zones_[z].lines)
      if (entry.order != 0 && entry.id == id && entry.state != line_state::event)
        return &entry;
  return nullptr;
}

zoned_sink::line* zoned_sink::find(std::uint32_t id) noexcept {
  // The same search; the line is this sink's own, so it may be changed.
  return const_cast<line*>(static_cast<const zoned_sink*>(this)->find(id));
}

bool zoned_sink::in_chain(const line& entry) const noexcept {
  if (chain_root_ == 0 || entry.id == 0) // no root without zoned_config::chain (begin)
    return false;
  if (entry.id == chain_root_)
    return true;
  // Under it: a parent of the entry, within chain_depth, is the root.
  std::uint32_t up = entry.parent;
  for (int step = 0; step < chain_depth && up != 0; ++step) {
    if (up == chain_root_)
      return true;
    const line* parent = find(up);
    up = parent != nullptr ? parent->parent : 0;
  }
  // Above it: the entry is a parent of the root, within chain_depth.
  const line* root = find(chain_root_);
  up = root != nullptr ? root->parent : 0;
  for (int step = 0; step < chain_depth && up != 0; ++step) {
    if (up == entry.id)
      return true;
    const line* parent = find(up);
    up = parent != nullptr ? parent->parent : 0;
  }
  return false;
}

namespace {
// The tag after `key` in `label`: up to a space, `&` or the end.
std::string_view tag_after(std::string_view label, std::string_view key) noexcept {
  const std::size_t at = label.find(key);
  if (at == std::string_view::npos)
    return {};
  const std::string_view rest = label.substr(at + key.size());
  return rest.substr(0, rest.find_first_of(" &"));
}
} // namespace

void zoned_sink::take_visitor(std::string_view label) noexcept {
  if (label.find(config_.visitor_stream) == std::string_view::npos)
    return;
  const std::string_view tag = tag_after(label, config_.visitor_key);
  if (tag.empty() || tag.size() > sizeof visitor_)
    return;
  std::memcpy(visitor_, tag.data(), tag.size());
  visitor_used_ = static_cast<std::uint8_t>(tag.size());
}

bool zoned_sink::visitors(const line& entry) const noexcept {
  if (visitor_used_ == 0)
    return false;
  // Each place the key is in the label, until one holds the whole tag.
  std::string_view label{entry.label, entry.label_used};
  for (std::size_t at = label.find(config_.visitor_key); at != std::string_view::npos;
       at = label.find(config_.visitor_key)) {
    label.remove_prefix(at + config_.visitor_key.size());
    if (label.substr(0, label.find_first_of(" &")) == std::string_view(visitor_, visitor_used_))
      return true;
  }
  return false;
}

zoned_sink::bar* zoned_sink::find_bar(std::size_t lane, std::uint32_t id) noexcept {
  if (id == 0)
    return nullptr;
  for (bar& b : bars_[lane])
    if (b.id == id)
      return &b;
  return nullptr;
}

std::uint8_t zoned_sink::free_sub_row(std::size_t lane, time::instant at,
                                      const bar& self) const noexcept {
  // A finished bar keeps its sub-row while a bar starting now would still touch it: until
  // its end, and at least the time its least width (and a pixel each side) spans.
  const rect& tracks = layout_.tracks;
  const std::int64_t clear_ns =
      tracks.width > 0 ? config_.window.ns / tracks.width * (bar_min_width + 2) * layout_.scale
                       : 0; // divided first, so a window of years still does not overflow
  std::array<bool, lane_slots> taken{};
  for (const bar& other : bars_[lane]) {
    if (&other == &self || other.id == 0 || other.sub_row >= lane_slots)
      continue;
    const time::instant clear = std::max(other.ended, other.started + time::nanoseconds(clear_ns));
    if (other.state == line_state::live || at < clear)
      taken[other.sub_row] = true;
  }
  for (std::uint8_t row = 0; row < lane_slots; ++row)
    if (!taken[row])
      return row;
  return lane_slots;
}

zoned_sink::line* zoned_sink::take(std::size_t zone) noexcept {
  // A free slot, else the line ended longest ago (the oldest made that is not live).
  line* oldest = nullptr;
  for (line& entry : zones_[zone].lines) {
    if (entry.order == 0)
      return &entry;
    if (entry.state != line_state::live && (oldest == nullptr || entry.order < oldest->order))
      oldest = &entry;
  }
  return oldest;
}

void zoned_sink::begin(const log::record& rec, lane_place where, line_state state) noexcept {
  const bool live = state == line_state::live;
  const std::uint32_t id = live ? rec.op_id() : 0;
  const auto lane = static_cast<std::size_t>(where.lane);
  const lane_category own = kind(lane, where.member);
  // Its bar: the lane's next slot, whatever it held (the oldest in the lane).
  bar& b = bars_[lane][next_bar_[lane]];
  next_bar_[lane] = static_cast<std::uint8_t>((next_bar_[lane] + 1) % lane_bars);
  b = bar{.id = id == 0 ? 0xffffffffu : id, .started = rec.at, .ended = rec.at, .state = state};
  b.member = where.member;
  // A one-shot event is a tick across the track and takes no sub-row (lane_slots).
  b.tick = state == line_state::event;
  b.sub_row = b.tick ? lane_slots : free_sub_row(lane, rec.at, b);
  changed_ = true;
  line* entry = take(own.zone);
  if (entry == nullptr) { // every line of the zone is live: counted, not shown
    ++stats_.untracked;
    if (live)
      ++untracked_live_;
    return;
  }
  *entry = line{};
  entry->id = id;
  entry->parent = live ? rec.parent() : 0;
  entry->order = ++lines_made_;
  entry->started = rec.at;
  entry->ended = rec.at;
  entry->state = state;
  entry->lane = static_cast<std::uint8_t>(lane);
  entry->member = where.member;
  entry->label_used = message_into(entry->label, rec);
  log::buffer_out at(std::span<char>(entry->start, sizeof entry->start));
  clock_.write(at, rec.at, config_.uptime_origin);
  entry->start_used = static_cast<std::uint8_t>(at.text().size());
  if (live)
    ++live_;
  // The chain's root: a request (a served lane's start) whose parent is no request, so a
  // fetch a request starts is in its chain and does not take its place.
  if (config_.chain && live && own.served) {
    const line* parent = find(entry->parent);
    if (parent == nullptr || !kind(parent->lane, parent->member).served)
      chain_root_ = id;
  }
  if (!config_.visitor_key.empty() && live && own.served)
    take_visitor({entry->label, entry->label_used});
}

void zoned_sink::end(const log::record& rec, line_state state) noexcept {
  const lane_place where = lane_of(rec.cat().id);
  if (where.lane < 0)
    return;
  changed_ = true;
  const auto lane = static_cast<std::size_t>(where.lane);
  if (bar* b = find_bar(lane, rec.op_id())) {
    b->state = state;
    b->ended = rec.at;
  }
  const bool served = state == line_state::done && kind(lane, where.member).served;
  line* entry = find(rec.op_id());
  if (entry == nullptr) {
    if (untracked_live_ != 0) {
      --untracked_live_;
      served_ += served ? 1 : 0;
    } else {
      ++stats_.orphans;
    }
    return;
  }
  if (entry->state == line_state::live)
    --live_;
  else if (entry->state != line_state::unknown)
    return; // ended already: a second end changes nothing
  entry->state = state;
  entry->ended = rec.at;
  state_into(*entry, rec);
  served_ += served ? 1 : 0;
}

void zoned_sink::lose_open(time::instant at) noexcept {
  for (std::size_t z = 0; z < config_.zones.size(); ++z)
    for (line& entry : zones_[z].lines)
      if (entry.order != 0 && entry.state == line_state::live) {
        entry.state = line_state::unknown;
        entry.ended = at;
        entry.text_used = keep(entry.text, "unknown: records were lost");
        entry.wait_used = 0; // its wait, unknown too
      }
  for (std::size_t lane = 0; lane < config_.lanes.size(); ++lane)
    for (bar& b : bars_[lane])
      if (b.id != 0 && b.state == line_state::live) {
        b.state = line_state::unknown;
        b.ended = at;
      }
  live_ = 0;
  untracked_live_ = 0;
  changed_ = true;
}

void zoned_sink::write(const log::record& rec) noexcept {
  if (!drawable_)
    return;
  const log::kind what = rec.kind();
  if (what == log::kind::drops) {
    lose_open(rec.at);
  } else if (what == log::kind::event || what == log::kind::start) {
    const lane_place where = lane_of(rec.cat().id);
    if (where.lane < 0)
      return;
    begin(rec, where, what == log::kind::start ? line_state::live : line_state::event);
  } else if (what == log::kind::progress) {
    line* entry = find(rec.op_id());
    if (entry == nullptr) {
      ++stats_.orphans;
      return;
    }
    if (rec.where->wait != log::wait_mark::none) {
      if (entry->state == line_state::live) // a wait of an ended line is over
        wait_into(*entry, rec);
    } else if (entry->state == line_state::live || entry->state == line_state::unknown) {
      state_into(*entry, rec);
    } else {
      append_into(*entry, rec); // after its end: added to what the end said
    }
    changed_ = true;
  } else {
    end(rec, what == log::kind::done     ? line_state::done
             : what == log::kind::failed ? line_state::failed
                                         : line_state::cancelled);
  }
  wake();
}

void zoned_sink::status(std::string_view text) noexcept {
  status_used_ = keep(status_, text);
  changed_ = true;
  wake();
}

void zoned_sink::busy(std::uint8_t percent) noexcept {
  busy_ = std::min<std::uint8_t>(percent, 100);
  changed_ = true;
  wake();
}

void zoned_sink::timed(time::duration took) noexcept {
  const std::uint64_t ns = took.ns > 0 ? static_cast<std::uint64_t>(took.ns) : 0;
  stats_.frame_ns_last = ns;
  stats_.frame_ns_max = std::max(stats_.frame_ns_max, ns);
  stats_.frame_ns_total += ns;
}

void zoned_sink::wake() noexcept {
  if (waker_ != nullptr)
    waker_->request_cancel();
}

std::uint32_t zoned_sink::zone_rows(std::size_t zone) const noexcept {
  return zone < config_.zones.size() && drawable_ ? zones_[zone].rows : 0;
}

zoned_sink::row_view zoned_sink::shown(std::size_t zone, std::size_t row) const noexcept {
  if (zone >= config_.zones.size() || row >= zones_[zone].rows)
    return {};
  const zone_rows_t& z = zones_[zone];
  if (z.slot[row] < 0)
    return {};
  const line& entry = z.lines[static_cast<std::size_t>(z.slot[row])];
  return {.id = entry.id,
          .state = entry.state,
          .pinned = z.pinned[row],
          .chain = z.chain[row],
          .you = z.you[row],
          .start = {entry.start, entry.start_used},
          .category = kind(entry.lane, entry.member).name,
          .label = {entry.label, entry.label_used},
          .text = {entry.text, entry.text_used},
          .wait = {entry.wait, entry.wait_used},
          .deadline = entry.wait_used != 0 && entry.deadline,
          .until = entry.until};
}

} // namespace vtr::canvas
