// Which stream sends next (RFC 9218; connection.hpp's next_stream). The streams that can send stand
// in lines, so that the choice looks at the first of one or two and not at every stream: for each
// urgency one line of the streams that are not incremental, by their ID, and one of the incremental
// ones, the longest unserved first.
//
// In a line is each stream that we may still send on, and that has bytes and an open window of its
// own, or only its end to send. The connection's window is not part of it: while that is shut, only
// ends can go, and next_stream() looks for one through the lines.
//
// A line is a ring through its slots (`before`, `after`), so its last is the first's `before`. A
// stream looks for its place from the end: one that was just served, and one that has just begun,
// belong there.
#include <bit>
#include <vtr/http2/connection.hpp>

namespace vtr::http2 {

namespace {
unsigned line_of(const priority& p) noexcept { return p.urgency * 2u + (p.incremental ? 1u : 0u); }
// Of two streams of one line.
bool goes_first(const stream_slot& a, const stream_slot& b) noexcept {
  if (a.prio.incremental && a.served != b.served)
    return a.served < b.served;
  return a.id < b.id;
}
} // namespace

void connection::line_up(stream_slot& s) noexcept {
  const bool can = (s.state == stream_state::open || s.state == stream_state::half_closed_remote) &&
                   (s.pending > 0 ? s.send_window > 0 : s.want_end);
  if (can && s.after == 0)
    enter_line(s);
  else if (!can && s.after != 0)
    leave_line(s);
}

void connection::enter_line(stream_slot& s) noexcept {
  const auto place = static_cast<std::uint32_t>(&s - st_.streams.data()) + 1;
  const unsigned line = line_of(s.prio);
  std::uint32_t& first = line_first_[line];
  if (((lines_ >> line) & 1u) == 0) {
    lines_ = static_cast<std::uint16_t>(lines_ | (1u << line));
    first = s.after = s.before = place;
    return;
  }
  const std::uint32_t last = at(first).before;
  std::uint32_t before = last;
  bool leads = false;
  while (goes_first(s, at(before))) {
    leads = before == first;
    before = at(before).before;
    if (leads)
      break; // before all: in the ring, between the last and the first
  }
  s.before = before;
  s.after = at(before).after;
  at(s.after).before = place;
  at(before).after = place;
  if (leads)
    first = place;
}

void connection::leave_line(stream_slot& s) noexcept {
  const auto place = static_cast<std::uint32_t>(&s - st_.streams.data()) + 1;
  const unsigned line = line_of(s.prio);
  if (s.after == place) {
    lines_ = static_cast<std::uint16_t>(lines_ & ~(1u << line));
  } else {
    at(s.before).after = s.after;
    at(s.after).before = s.before;
    if (line_first_[line] == place)
      line_first_[line] = s.after;
  }
  s.before = s.after = 0;
}

// The first of a line that the connection's window lets send; null without one.
const stream_slot* connection::first_of(unsigned line) const noexcept {
  if (((lines_ >> line) & 1u) == 0)
    return nullptr;
  const std::uint32_t first = line_first_[line];
  if (conn_send_ > 0)
    return &at(first);
  std::uint32_t place = first;
  do {
    const stream_slot& s = at(place);
    if (s.pending == 0)
      return &s;
    place = s.after;
  } while (place != first);
  return nullptr;
}

std::uint32_t connection::next_stream() const noexcept {
  for (unsigned left = lines_; left != 0;) {
    const unsigned urgency = static_cast<unsigned>(std::countr_zero(left)) / 2;
    const stream_slot* in_order = first_of(urgency * 2);
    const stream_slot* in_turn = first_of(urgency * 2 + 1);
    if (in_order != nullptr && in_turn != nullptr)
      return ((prefer_incremental_ >> urgency) & 1u) != 0 ? in_turn->id : in_order->id;
    if (in_order != nullptr || in_turn != nullptr)
      return in_order != nullptr ? in_order->id : in_turn->id;
    left &= ~(3u << (urgency * 2)); // all of them wait for the connection's window
  }
  return 0;
}

} // namespace vtr::http2
