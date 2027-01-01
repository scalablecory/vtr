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

// A full ring's tail: the writer has more for it. Two packets on their way, or ready to go, bring
// an ACK without the peer's delay (RFC 9000 13.2.2), and with it room, or a probe timeout brings a
// turn. With fewer it goes, as the last that the peer would hear of. So does what a window of the
// peer's ends in: an ACK does not open that.
bool connection::release_held(bool now) noexcept {
  const std::uint64_t packets =
      spaces_[static_cast<std::size_t>(level::application)].ack_eliciting_in_flight;
  const std::uint64_t credit = left(tx_max_data_, tx_data_);
  bool stays = false;
  for (detail::stream_slot& s : mem_.streams) {
    if (!s.used || s.tx.next == s.tx.end)
      continue;
    const std::uint64_t held = s.held(credit);
    if (!now && s.was_blocked && held == s.tx.end - s.tx.next &&
        packets + held / cfg_.max_datagram_size >= 2)
      stays = true;
    else
      s.flush = true;
  }
  return stays;
}

} // namespace vtr::quic
