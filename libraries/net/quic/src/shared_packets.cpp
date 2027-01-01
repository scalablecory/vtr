// connection: bytes written with io::more on several streams that fill packets together
// (connection::share_packets), for who sends for all streams of a connection at once.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vtr/quic/connection.hpp>
#include <vtr/quic/detail/stream_slot.hpp>

namespace vtr::quic {

namespace {
std::uint64_t left(std::uint64_t limit, std::uint64_t used) noexcept {
  return limit > used ? limit - used : 0;
}
} // namespace

// In the order in which add_stream_frames takes them, and no more than a packet has frames for:
// what it cannot have does not fill it.
bool connection::held_fills_packet() const noexcept {
  const std::uint64_t credit = left(tx_max_data_, tx_data_);
  const std::size_t n = mem_.streams.size();
  const std::size_t enough = cfg_.max_datagram_size - 64;
  std::size_t frames = 0, octets = 0;
  for (std::size_t i = 0; i < n && frames < max_frames_per_packet && octets < enough; ++i) {
    const detail::stream_slot& s = mem_.streams[(rr_ + i) % n];
    const auto held = static_cast<std::size_t>(std::min<std::uint64_t>(s.held(credit), enough));
    if (held == 0)
      continue;
    octets += stream_header_size(s.id, s.tx.next, held) + held;
    ++frames;
  }
  return octets >= enough;
}

bool connection::holds() const noexcept {
  const std::uint64_t credit = left(tx_max_data_, tx_data_);
  return may_send_new(spaces_[static_cast<std::size_t>(level::application)]) &&
         std::any_of(mem_.streams.begin(), mem_.streams.end(),
                     [&](const detail::stream_slot& s) { return s.held(credit) != 0; });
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
         s.tx.end - s.tx.next + packet <= left(tx_max_data_, tx_data_);
}

bool connection::release_held(bool now) noexcept {
  bool stays = false;
  for (detail::stream_slot& s : mem_.streams) {
    if (!s.used || s.tx.next == s.tx.end)
      continue;
    if (now)
      s.cut = false;
    if (tail_waits(s))
      stays |= !s.flush;
    else
      s.flush = true;
  }
  return stays;
}

} // namespace vtr::quic
