// connection: where each stream waits for its turn to send (connection::touch), and bytes written
// with io::more on several streams that fill packets together (connection::share_packets), for who
// sends for all streams of a connection at once.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vtr/quic/connection.hpp>
#include <vtr/quic/detail/stream_slot.hpp>

namespace vtr::quic {

namespace {
// `s` is in `list` from here on, at its end, or no longer in it.
template <class Hook>
void keep_in(intrusive_list<detail::stream_slot, Hook>& list, detail::stream_slot& s,
             bool in) noexcept {
  if (static_cast<Hook&>(s).linked() == in)
    return;
  if (in)
    list.push_back(s);
  else
    list.erase(s);
}
// The same for the one of `lists` that `as` names, out of the one of `now`.
template <class Lists, class Which>
void move_to(Lists& lists, detail::stream_slot& s, Which& now, Which as) noexcept {
  if (now == as)
    return;
  if (now != Which::none)
    lists[static_cast<std::size_t>(now)].erase(s);
  now = as;
  if (as != Which::none)
    lists[static_cast<std::size_t>(as)].push_back(s);
}
} // namespace

std::uint64_t connection::credit() const noexcept {
  return tx_max_data_ > tx_data_ ? tx_max_data_ - tx_data_ : 0;
}

detail::data_turn connection::turn_of(const detail::stream_slot& s) const noexcept {
  using enum detail::data_turn;
  if ((s.tx_state != detail::send_state::send && s.tx_state != detail::send_state::data_sent) ||
      s.tx.end == s.tx.next || s.tx.next >= s.tx_limit)
    return none;
  if (s.fin || s.tx.end - s.tx.next >= worth_a_packet())
    return ready;
  if (tail_waits(s))
    return s.flush ? late : tail;
  return s.flush ? ready : held;
}

void connection::touch(detail::stream_slot& s) noexcept {
  using detail::send_state;
  const bool sends = s.tx_state == send_state::send || s.tx_state == send_state::data_sent;
  if (sends && s.tx.next == s.tx.end && !s.tx.has_lost() && !s.fin_pending) {
    s.flush = false;
    if (s.fin)
      s.tx_state = send_state::data_sent;
  }
  // Blocked by flow control: it says so once per limit (4.1).
  if (sends && s.tx.end > s.tx.next && s.tx.next >= s.tx_limit && s.blocked_at != s.tx_limit &&
      (s.flush || s.fin || s.tx.end - s.tx.next >= worth_a_packet())) {
    s.blocked_at = s.tx_limit;
    s.blocked_pending = true;
  }
  keep_in(events_, s, s.has_event());
  keep_in(owed_, s,
          s.owes_frame() ||
              (sends && (s.tx.has_lost() || (s.fin_pending && s.tx.next == s.fin_at))));
  move_to(data_, s, s.turn, turn_of(s));
  const bool waits = sends && s.tx.end > s.tx.next && !s.fin;
  move_to(held_, s, s.held_as,
          waits && tail_waits(s) ? (s.flush ? detail::hold::late : detail::hold::tail)
          : waits && !s.flush    ? detail::hold::more
                                 : detail::hold::none);
  if (s.turn == detail::data_turn::ready)
    note_blocked();
  const bool unsettled = s.tx_state != send_state::reset_sent &&
                         s.tx_state != send_state::reset_recvd &&
                         (s.tx.end != s.tx.base || (s.fin && !s.fin_acked));
  if (unsettled != s.unsettled) {
    s.unsettled = unsettled;
    unsettled_[is_uni(s.id)] += unsettled ? 1 : -1;
  }
}

void connection::note_blocked() noexcept {
  if (credit() == 0 && data_blocked_at_ != tx_max_data_) {
    data_blocked_at_ = tx_max_data_;
    data_blocked_pending_ = true;
  }
}

// In the order in which add_stream_frames takes them, and no more than a packet has frames for:
// what it cannot have does not fill it.
bool connection::held_fills_packet() const noexcept {
  const std::uint64_t left = credit();
  const std::size_t enough = worth_a_packet();
  std::size_t frames = 0, octets = 0;
  for (const auto turn : {detail::data_turn::held, detail::data_turn::tail})
    for (const detail::stream_slot& s : data_[static_cast<std::size_t>(turn)]) {
      const auto held = static_cast<std::size_t>(std::min<std::uint64_t>(s.held(left), enough));
      if (held == 0 || frames == max_frames_per_packet || octets >= enough)
        break;
      octets += stream_header_size(s.id, s.tx.next, held) + held;
      ++frames;
    }
  return octets >= enough;
}

bool connection::holds() const noexcept {
  return credit() != 0 && may_send_new(spaces_[static_cast<std::size_t>(level::application)]) &&
         !(waiting(detail::data_turn::held).empty() && waiting(detail::data_turn::tail).empty());
}

// A full ring's tail: the writer has more for it. What is on its way of this stream brings room
// with its ACKs, of which the writer hears, or a probe timeout brings a turn. Over a path whose
// round trip empties the ring, the tail's part of the ring carries nothing meanwhile: so only where
// that is small. And only where the peer's windows have room for a packet more: else what the
// writer brings cannot fill this one, and an ACK does not open them. Bytes of a write that was
// taken whole and flushed have left first: that promise is not the tail's to break (0293 item 3).
bool connection::tail_waits(const detail::stream_slot& s) const noexcept {
  // Packets of the stream beside the tail. Two bring an ACK without the peer's delay (RFC 9000
  // 13.2.2), which is enough for who writes for all streams: another one's packet takes the tail.
  // A stream alone wants more. With two, a page of 300,000 octets from a ring of 8 KiB took 420 ms
  // and not 380 (100 Mbit/s, 5 ms each way), though in 258 datagrams and not 381.
  const std::uint64_t least = shares_ ? 2 : 16;
  const std::uint64_t packet = cfg_.max_datagram_size;
  return s.cut && s.promised == 0 && s.tx_state == detail::send_state::send &&
         s.tx.end - s.tx.base >= (least + 1) * packet && s.tx.end + packet <= s.tx_limit &&
         s.tx.end - s.tx.next + packet <= credit();
}

// Every stream that is looked at leaves its list, but for the tails that stay, which are not
// looked at one by one: the ACK that brings one room, or a change of its windows, touches it.
bool connection::release_held(bool now) noexcept {
  auto& [more, tail, late] = held_;
  while (!more.empty()) {
    detail::stream_slot& s = more.front();
    s.flush = !tail_waits(s);
    touch(s);
  }
  for (auto* const list : {&tail, &late})
    while (now && !list->empty()) {
      detail::stream_slot& s = list->front();
      s.cut = false;
      s.flush = true;
      touch(s);
    }
  return !tail.empty();
}

} // namespace vtr::quic
