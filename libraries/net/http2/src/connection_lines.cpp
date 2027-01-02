// Which stream sends next (RFC 9218; connection.hpp's next_stream). The streams that can send stand
// in lines, so that the choice looks at the first of each and not at every stream. In a line is
// each stream that we may still send on, and that has bytes and an open window of its own, or only
// its end to send.
//
// There are four: the streams with bytes and those with only an end are apart, since the
// connection's window holds back the first and not the second, and so are those that are
// incremental and those that are not. Each is a heap, the most urgent first, and of one urgency
// the lowest ID or, when they are incremental, the longest unserved. To enter or leave one takes
// the logarithm of its length, and nothing when it was the only one.
#include <vtr/http2/connection.hpp>

namespace vtr::http2 {

namespace {
constexpr unsigned only_ends = 2, in_turns = 1; // added up, a line's number

// The place in its line, as a heap's key: the urgency, and behind it one that no other stream of
// the line has. One never served comes before those that were, by its ID.
std::int64_t place_of(const stream_record& s) noexcept {
  const std::uint64_t behind =
      !s.prio.incremental || s.served == 0 ? s.id : (std::uint64_t{1} << 31) + s.served;
  return static_cast<std::int64_t>((std::uint64_t{s.prio.urgency} << 60) + behind);
}
// Of the first of two lines, each null without one: the one that goes before the other.
const stream_record* earlier(const stream_record* a, const stream_record* b) noexcept {
  if (a == nullptr || b == nullptr)
    return a == nullptr ? b : a;
  return b->when < a->when ? b : a;
}
} // namespace

void connection::line_up(stream_record& s) noexcept {
  if (s.state == stream_state::idle_prioritized)
    return; // in the line of these, by its ID alone
  const bool can = (s.state == stream_state::open || s.state == stream_state::half_closed_remote) &&
                   (s.pending > 0 ? s.send_window > 0 : s.want_end);
  if (!can) {
    if (s.armed())
      leave_line(s);
    return;
  }
  const unsigned line = (s.pending > 0 ? 0 : only_ends) + (s.prio.incremental ? in_turns : 0);
  const std::int64_t place = place_of(s);
  if (s.armed()) {
    if (s.line == line && s.when.ns == place)
      return;
    leave_line(s);
  }
  enter_line(s, line, place);
}

void connection::enter_line(stream_record& s, unsigned line, std::int64_t place) noexcept {
  s.line = static_cast<std::uint8_t>(line);
  s.when = {place};
  lines_[line].insert(s);
}

void connection::leave_line(stream_record& s) noexcept { lines_[s.line].erase(s); }

std::uint32_t connection::next_stream() const noexcept {
  const bool open = conn_send_ > 0; // else only ends can go
  const stream_record* const in_order = earlier(open ? first_of(0) : nullptr, first_of(only_ends));
  const stream_record* const in_turn =
      earlier(open ? first_of(in_turns) : nullptr, first_of(only_ends + in_turns));
  if (in_order == nullptr || in_turn == nullptr)
    return in_order != nullptr ? in_order->id : in_turn != nullptr ? in_turn->id : 0;
  const unsigned urgency = in_order->prio.urgency;
  if (urgency != in_turn->prio.urgency)
    return urgency < in_turn->prio.urgency ? in_order->id : in_turn->id;
  return ((prefer_incremental_ >> urgency) & 1u) != 0 ? in_turn->id : in_order->id;
}

} // namespace vtr::http2
