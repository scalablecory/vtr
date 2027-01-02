// connection: the search for larger datagrams (RFC 9000 14.3, RFC 8899), for a connection whose
// memory has a larger_datagrams.
#include <algorithm>
#include <utility>
#include <vtr/quic/connection.hpp>
#include <vtr/quic/larger_datagrams.hpp>

namespace vtr::quic {

namespace {
// Who has sent so many has more than one answer of a few packets to send: a probe costs one.
constexpr std::uint8_t full_before_probe = 16;
constexpr std::uint8_t max_probes = 3; // MAX_PROBES (RFC 8899 5.1.2)
// Larger packets lost in a row that say that the path takes them no more (RFC 8899 4.3).
constexpr std::uint8_t missing_for_fall = 3;
constexpr std::uint8_t falls_before_wait = 3;         // a path that takes some of them
constexpr duration search_again = time::seconds(600); // PMTU_RAISE_TIMER (RFC 8899 5.1.1)
constexpr std::size_t app = level_count - 1;          // the only level that is left by then
static_assert(static_cast<std::size_t>(level::application) == app);
} // namespace

constinit const larger_datagrams::calls larger_datagrams::ours{.begin = &begin,
                                                               .next = &next,
                                                               .sent = &sent,
                                                               .acked = &acked,
                                                               .lost = &lost,
                                                               .new_host = &new_host};

void larger_datagrams::begin(larger_datagrams& larger) noexcept { larger.now_ = {}; }

// RFC 8899 3: the congestion window stays as many bytes as it was. Other bytes fill a packet now,
// but each stream keeps its place (touch) until it is looked at again: who waits to send has its
// turn with what it has, and io::more may hold a little more than a packet until the next write,
// flush or release_held.
void larger_datagrams::use(connection& c, std::size_t octets) noexcept {
  c.cfg_.max_datagram_size = octets;
  c.cc_.set_datagram(octets);
}

std::size_t larger_datagrams::next(connection& c, std::size_t room, std::size_t& limit) noexcept {
  state& now = c.mem_.larger->now_;
  if (!c.confirmed_ || c.state_ != conn_state::established) // nor are its last words a probe
    return 0;
  if (now.small == 0)
    now.small = static_cast<std::uint16_t>(c.cfg_.max_datagram_size);
  const auto& path = c.paths_[c.active_];
  const auto& space = c.spaces_[app];
  // A probe timeout's packet tells whether anything arrives, and a path's challenge whether the
  // address is the peer's (9000 8.2.1): not whether large ones do.
  if (space.probe || path.challenge_pending || path.response_pending) {
    limit = std::min(limit, std::size_t{now.small});
    return 0;
  }
  const auto peer = static_cast<std::size_t>(
      std::min<std::uint64_t>(c.peer_tp_.max_udp_payload_size, std::uint64_t{size}));
  const std::size_t wanted = std::min(room, peer);
  if (now.probe != none || now.full < full_before_probe || wanted <= c.cfg_.max_datagram_size ||
      c.cfg_.max_datagram_size != now.small || c.now_ < now.next || !path.validated ||
      path.challenge_outstanding || !c.may_send_new(space) || !c.has_eliciting(level::application))
    return 0;
  now.sending = true;
  return wanted;
}

void larger_datagrams::sent(connection& c, std::size_t octets) noexcept {
  state& now = c.mem_.larger->now_;
  if (now.sending) {
    now.sending = false;
    if (octets != 0) {
      now.probe = c.spaces_[app].largest_sent;
      ++now.probes;
    }
  } else if (now.small != 0 && now.full < full_before_probe &&
             octets + 64 >= c.cfg_.max_datagram_size) {
    ++now.full;
  }
}

void larger_datagrams::acked(connection& c, const detail::sent_packet& packet) noexcept {
  state& now = c.mem_.larger->now_;
  if (c.mem_.larger->is_probe(packet)) {
    now.probe = none;
    if (std::exchange(now.of_another_path, false))
      return;
    now.tries = 0;
    use(c, packet.size);
  } else if (now.small == 0 || packet.size <= now.small || packet.epoch != c.epoch_) {
    return;
  }
  now.arrived = std::max(now.arrived, packet.pn);
  now.missing = 0;
}

bool larger_datagrams::lost(connection& c, const detail::sent_packet& packet) noexcept {
  state& now = c.mem_.larger->now_;
  if (c.mem_.larger->is_probe(packet)) {
    now.probe = none;
    if (std::exchange(now.of_another_path, false))
      return true;
    ++now.probes_lost;
    if (++now.tries == max_probes) {
      now.tries = 0;
      now.next = c.now_ + search_again;
    }
    return true;
  }
  if (c.cfg_.max_datagram_size == now.small || packet.size <= now.small ||
      packet.epoch != c.epoch_ || packet.pn < now.arrived || ++now.missing < missing_for_fall)
    return false;
  use(c, now.small);
  now.missing = 0;
  ++now.falls;
  if (++now.falls_here == falls_before_wait) {
    now.falls_here = 0;
    now.next = c.now_ + search_again;
  }
  return false;
}

void larger_datagrams::new_host(connection& c) noexcept {
  state& now = c.mem_.larger->now_;
  if (now.small == 0)
    return;
  use(c, now.small);
  now.of_another_path = now.probe != none;
  now.next = instant::min();
  now.full = now.missing = now.tries = now.falls_here = 0;
}

} // namespace vtr::quic
