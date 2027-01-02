// The segment codec, the send buffer and byte ring, and tcp::connection's setup (reset,
// opens, SYN cookies), MSS and path MTU, state changes and the application's calls (read,
// write, close). Segment input is in tcp_input.cpp, output in tcp_output.cpp, the timers
// in tcp_timers.cpp, and loss recovery (SACK scoreboard, RACK-TLP) in tcp_recovery.cpp.
#include <vtr/ip/ipv4.hpp>
#include <vtr/tcp/tcp.hpp>

#include <cstring>

namespace vtr::tcp {
inline namespace VTR_TCP_ABI {

const char* to_string(state s) noexcept {
  switch (s) {
  case state::closed:
    return "CLOSED";
  case state::syn_sent:
    return "SYN-SENT";
  case state::syn_received:
    return "SYN-RECEIVED";
  case state::established:
    return "ESTABLISHED";
  case state::fin_wait_1:
    return "FIN-WAIT-1";
  case state::fin_wait_2:
    return "FIN-WAIT-2";
  case state::close_wait:
    return "CLOSE-WAIT";
  case state::closing:
    return "CLOSING";
  case state::last_ack:
    return "LAST-ACK";
  case state::time_wait:
    return "TIME-WAIT";
  }
  return "?";
}

// --- codec ------------------------------------------------------------------------------------

std::optional<segment> parse(std::span<const std::byte> d, io::ipv4_address src,
                             io::ipv4_address dst, bool verify_checksum) noexcept {
  if (d.size() < header_size)
    return std::nullopt;
  const std::size_t off = (std::to_integer<std::size_t>(d[12]) >> 4) * 4;
  if (off < header_size || off > d.size())
    return std::nullopt;
  if (verify_checksum) {
    auto sum =
        ip::pseudo_header_sum(src, dst, ip::proto::tcp, static_cast<std::uint16_t>(d.size()));
    if (ip::checksum_fold(ip::checksum_add(sum, d)) != 0)
      return std::nullopt;
  }
  segment s;
  s.source_port = load_be16(d.data());
  s.destination_port = load_be16(d.data() + 2);
  s.sequence = {load_be32(d.data() + 4)};
  s.acknowledgment = {load_be32(d.data() + 8)};
  // ECE and CWR (RFC 3168) only where ECN is built; otherwise they are ignored.
  s.flags = std::to_integer<std::uint8_t>(d[13]) & (has_ecn ? 0xff : 0x3f);
  s.window = load_be16(d.data() + 14);
  s.urgent = load_be16(d.data() + 18);
  // Options: MSS and window scale are interpreted; malformed options end parsing.
  for (std::size_t i = header_size; i < off;) {
    const auto kind = std::to_integer<std::uint8_t>(d[i]);
    if (kind == 0)
      break;
    if (kind == 1) {
      ++i;
      continue;
    }
    if (i + 1 >= off)
      break;
    const auto len = std::to_integer<std::uint8_t>(d[i + 1]);
    if (len < 2 || i + len > off)
      break;
    if (kind == 2 && len == 4)
      s.mss = load_be16(d.data() + i + 2);
    else if (kind == 3 && len == 3)
      s.wscale = static_cast<std::int8_t>(
          std::min<std::uint8_t>(std::to_integer<std::uint8_t>(d[i + 2]), max_window_shift));
#if VTR_TCP_TIMESTAMPS
    else if (kind == 8 && len == 10) {
      s.has_ts = true;
      s.tsval = load_be32(d.data() + i + 2);
      s.tsecr = load_be32(d.data() + i + 6);
    }
#endif
#if VTR_TCP_SACK
    else if (kind == 4 && len == 2)
      s.sack_permitted = true;
    else if (kind == 5 && len >= 10 && (len - 2) % 8 == 0) {
      const unsigned n = std::min<unsigned>((len - 2) / 8, max_sack_blocks);
      for (unsigned b = 0; b < n; ++b)
        s.sack[b] = {{load_be32(d.data() + i + 2 + 8 * b)}, {load_be32(d.data() + i + 6 + 8 * b)}};
      s.sack_count = static_cast<std::uint8_t>(n);
    }
#endif
    i += len;
  }
  s.payload = d.subspan(off);
  return s;
}

void write(std::span<std::byte> out, const segment& s, io::ipv4_address src, io::ipv4_address dst,
           bool offload) noexcept {
  const std::size_t hl = header_length(s);
  store_be16(out.data(), s.source_port);
  store_be16(out.data() + 2, s.destination_port);
  store_be32(out.data() + 4, s.sequence.v);
  store_be32(out.data() + 8, s.acknowledgment.v);
  out[12] = std::byte(static_cast<std::uint8_t>((hl / 4) << 4));
  out[13] = std::byte{s.flags};
  store_be16(out.data() + 14, s.window);
  store_be16(out.data() + 16, 0);
  store_be16(out.data() + 18, (s.flags & flag::urg) ? s.urgent : 0);
  std::size_t o = 20;
  if (s.mss) {
    out[o] = std::byte{2};
    out[o + 1] = std::byte{4};
    store_be16(out.data() + o + 2, s.mss);
    o += 4;
  }
  if (s.wscale >= 0) {
    out[o] = std::byte{1}; // NOP, so the option ends on a 4-byte boundary
    out[o + 1] = std::byte{3};
    out[o + 2] = std::byte{3};
    out[o + 3] = std::byte{static_cast<std::uint8_t>(s.wscale)};
    o += 4;
  }
#if VTR_TCP_TIMESTAMPS
  if (s.has_ts) { // NOP, NOP, kind 8, length 10 (RFC 7323 appendix A's layout)
    out[o] = out[o + 1] = std::byte{1};
    out[o + 2] = std::byte{8};
    out[o + 3] = std::byte{10};
    store_be32(out.data() + o + 4, s.tsval);
    store_be32(out.data() + o + 8, s.tsecr);
    o += timestamps_option_size;
  }
#endif
#if VTR_TCP_SACK
  if (s.sack_permitted) { // NOP, NOP, kind 4, length 2
    out[o] = out[o + 1] = std::byte{1};
    out[o + 2] = std::byte{4};
    out[o + 3] = std::byte{2};
    o += 4;
  }
  if (s.sack_count) { // NOP, NOP, kind 5, length 2 + 8n, then the blocks
    out[o] = out[o + 1] = std::byte{1};
    out[o + 2] = std::byte{5};
    out[o + 3] = std::byte{static_cast<std::uint8_t>(2 + 8 * s.sack_count)};
    for (unsigned b = 0; b < s.sack_count; ++b) {
      store_be32(out.data() + o + 4 + 8 * b, s.sack[b].begin.v);
      store_be32(out.data() + o + 8 + 8 * b, s.sack[b].end.v);
    }
  }
#endif
  (void)o;
  const auto len = static_cast<std::uint16_t>(out.size());
  if (offload) { // the device completes it (CHECKSUM_PARTIAL convention)
    store_be16(out.data() + 16, ip::partial_checksum(src, dst, ip::proto::tcp, len));
    return;
  }
  auto sum = ip::pseudo_header_sum(src, dst, ip::proto::tcp, len);
  store_be16(out.data() + 16, ip::checksum_fold(ip::checksum_add(sum, out)));
}

// --- send buffer ------------------------------------------------------------------------------

std::size_t send_buffer::push(std::span<const std::byte> d) noexcept {
  if (d.empty())
    return 0;
  if (count_ == 0 || !ranges_[last()].ring) {
    if (count_ == max_ranges)
      return 0;
    ranges_[(head_ + count_) % max_ranges] = {nullptr, 0, 0, true};
    ++count_;
  }
  const std::size_t n = ring_.push(d);
  ranges_[last()].len += static_cast<std::uint32_t>(n);
  size_ += n;
  if (n == 0 && ranges_[last()].len == 0)
    --count_; // nothing went in: drop the empty range
  return n;
}

bool send_buffer::push_external(std::span<const std::byte> d, std::uint16_t token) noexcept {
  if (!external_room())
    return false;
  ranges_[(head_ + count_) % max_ranges] = {d.data(), static_cast<std::uint32_t>(d.size()), token,
                                            false};
  ++count_;
  size_ += d.size();
  if (d.empty()) // nothing to send: done at once
    consume(0);
  return true;
}

std::size_t send_buffer::peek(std::size_t off, std::span<std::byte> out) const noexcept {
  std::size_t copied = 0, ring_off = 0;
  for (unsigned i = 0; i < count_ && copied < out.size(); ++i) {
    const range& r = ranges_[(head_ + i) % max_ranges];
    if (off >= r.len) {
      off -= r.len;
      if (r.ring)
        ring_off += r.len;
      continue;
    }
    const std::size_t n = std::min<std::size_t>(r.len - off, out.size() - copied);
    if (r.ring)
      ring_.peek(ring_off + off, out.subspan(copied, n));
    else
      std::memcpy(out.data() + copied, r.data + off, n);
    copied += n;
    if (r.ring)
      ring_off += r.len;
    off = 0;
  }
  return copied;
}

void send_buffer::consume(std::size_t n) noexcept {
  while (count_ > 0) {
    range& r = ranges_[head_];
    const std::size_t k = std::min<std::size_t>(n, r.len);
    if (r.ring)
      ring_.consume(k);
    else
      r.data += k;
    r.len -= static_cast<std::uint32_t>(k);
    size_ -= k;
    n -= k;
    if (r.len != 0)
      break;
    if (!r.ring)
      release(r.token);
    head_ = (head_ + 1) % max_ranges;
    --count_;
  }
}

void send_buffer::clear() noexcept {
  for (unsigned i = 0; i < count_; ++i)
    if (const range& r = ranges_[(head_ + i) % max_ranges]; !r.ring)
      release(r.token);
  ring_.clear();
  head_ = count_ = 0;
  size_ = 0;
}

// --- byte ring --------------------------------------------------------------------------------

std::size_t byte_ring::push(std::span<const std::byte> d) noexcept {
  std::size_t n = write_at(size_, d);
  size_ += n;
  return n;
}

// head_ and every offset are below the capacity, so a sum wraps at most once: a compare
// and a subtraction, not a division (tens of cycles on the per-segment path).
std::size_t byte_ring::wrap(std::size_t i) const noexcept {
  return i >= capacity_ ? i - capacity_ : i;
}

std::size_t byte_ring::write_at(std::size_t off, std::span<const std::byte> d) noexcept {
  if (off >= capacity_)
    return 0;
  VTR_ASSERT(has_storage());
  std::size_t n = std::min(d.size(), capacity_ - off);
  std::size_t pos = wrap(head_ + off);
  std::size_t first = std::min(n, capacity_ - pos);
  std::memcpy(data_ + pos, d.data(), first);
  std::memcpy(data_, d.data() + first, n - first);
  return n;
}

std::size_t byte_ring::peek(std::size_t off, std::span<std::byte> out) const noexcept {
  if (off >= size_)
    return 0;
  VTR_ASSERT(has_storage());
  std::size_t n = std::min(out.size(), size_ - off);
  std::size_t pos = wrap(head_ + off);
  std::size_t first = std::min(n, capacity_ - pos);
  std::memcpy(out.data(), data_ + pos, first);
  std::memcpy(out.data() + first, data_, n - first);
  return n;
}

void byte_ring::consume(std::size_t n) noexcept {
  n = std::min(n, size_);
  if (capacity_ == 0)
    return;
  head_ = wrap(head_ + n);
  size_ -= n;
  // The head is never reset when empty: out-of-order bytes may already sit past it.
}

// --- connection -------------------------------------------------------------------------------

void connection::start_over(buffer_pool& rx, byte_ring tx, const config& cfg,
                            challenge_limiter* limiter) noexcept {
  this->~connection();
  new (this) connection();
  cfg_ = cfg;
  limiter_ = limiter;
  rx_.take_from(rx);
  tx_ = send_buffer(tx);
  rto_ = cfg.rto_initial;
  rcv_mss_ = std::min<std::uint16_t>(cfg.mss, 536);
  // A peer without the MSS option: 536 (RFC 9293 3.7.1), but never more than this host
  // may send (`config::mss`, which the host keeps within its interface MTU: MMS_S).
  mss_negotiated_ = std::min<std::uint16_t>(cfg.mss, 536);
}

void connection::open_active(seq iss, time::instant now, std::uint32_t ts_offset) noexcept {
  (void)now;
  iss_ = iss;
  snd_una_ = snd_nxt_ = snd_max_ = recover_ = iss;
  data_seq_ = iss + 1;
#if VTR_TCP_RACK
  rack_fack_ = rack_end_seq_ = tlp_end_ = iss; // modular compares: from the ISS
  reo_round_end_ = rxt_begin_ = rxt_next_ = iss;
#endif
  ws_offered_ = cfg_.window_scaling;
#if VTR_TCP_TIMESTAMPS
  ts_offered_ = cfg_.timestamps;
  ts_offset_ = ts_offset;
  ts_rtt_seq_ = iss; // modular compares: from the ISS, not from 0
#else
  (void)ts_offset;
#endif
#if VTR_TCP_SACK
  sack_offered_ = cfg_.sack;
#endif
#if VTR_TCP_ECN
  ecn_offered_ = cfg_.ecn == config::ecn_use::request;
  ecn_recover_ = iss; // sequence comparisons are modular: from the ISS, not from 0
#endif
  cc_.init(mss_, cfg_.initial_window);
  state_ = state::syn_sent;
}

void connection::open_passive(const segment& syn, seq iss, time::instant now,
                              std::uint32_t ts_offset) noexcept {
  iss_ = iss;
  snd_una_ = snd_nxt_ = snd_max_ = recover_ = iss;
  data_seq_ = iss + 1;
#if VTR_TCP_RACK
  rack_fack_ = rack_end_seq_ = tlp_end_ = iss;
  reo_round_end_ = rxt_begin_ = rxt_next_ = iss;
#endif
  irs_ = syn.sequence;
  rcv_nxt_ = syn.sequence + 1;
#if VTR_TCP_TIMESTAMPS
  // Timestamps on if the SYN carried them and we allow them (RFC 7323 3.2); TS.Recent
  // starts at the SYN's TSval, which our SYN-ACK echoes.
  ts_offset_ = ts_offset;
  ts_rtt_seq_ = iss;
  if (cfg_.timestamps && syn.has_ts) {
    ts_on_ = ts_offered_ = true;
    ts_recent_ = syn.tsval;
    ts_recent_at_ = now;
  }
#else
  (void)ts_offset;
#endif
#if VTR_TCP_SACK
  // SACK on if the SYN permitted it and we allow it; the SYN-ACK says so (RFC 2018 2).
  sack_on_ = sack_offered_ = cfg_.sack && syn.sack_permitted;
#endif
#if VTR_TCP_ECN
  // An ECN-setup SYN carries ECE and CWR; the SYN-ACK then carries ECE alone (RFC 3168
  // 6.1.1).
  ecn_on_ = cfg_.ecn != config::ecn_use::off && syn.has(flag::ece) && syn.has(flag::cwr);
  ecn_recover_ = iss;
#endif
  if (syn.mss)
    mss_negotiated_ = std::clamp(syn.mss, std::min(cfg_.min_mss, cfg_.mss), cfg_.mss);
  update_mss();
  // Window scaling only if the peer offered it and we allow it (RFC 7323 2.2).
  if (cfg_.window_scaling && syn.wscale >= 0) {
    ws_offered_ = true;
    snd_shift_ = static_cast<std::uint8_t>(syn.wscale);
    rcv_shift_ = window_shift_for(cfg_.largest_window);
  }
  start_receiving(rcv_nxt_, now);
  snd_wnd_ = syn.window; // never scaled in a SYN
  max_snd_wnd_ = snd_wnd_;
  note_activity(now);
  snd_wl1_ = syn.sequence;
  snd_wl2_ = iss;
  cc_.init(mss_, cfg_.initial_window);
  state_ = state::syn_received;
}

void connection::update_mss() noexcept {
  std::uint16_t m = std::min(mss_negotiated_, mss_path_);
  std::uint16_t link = mss_link_;
#if VTR_TCP_TIMESTAMPS
  // Every segment carries the 12 option bytes, out of the MSS (RFC 6691, RFC 7323 3.2).
  constexpr auto opt = static_cast<std::uint16_t>(timestamps_option_size);
  if (ts_on_) {
    m = m > opt + 64 ? static_cast<std::uint16_t>(m - opt) : 64;
    link = link > opt ? static_cast<std::uint16_t>(link - opt) : 1;
  }
#endif
  // The interface's own limit has no floor: nothing larger leaves the host.
  mss_ = std::min(m, link);
}

std::uint8_t window_shift_for(std::size_t largest) noexcept {
  std::uint8_t sh = 0;
  while (sh < max_window_shift && (largest >> sh) > 65535)
    ++sh;
  return sh;
}

std::uint32_t connection::largest_window() const noexcept {
  std::uint32_t most = 65535U << rcv_shift_;
#if VTR_TCP_TIMESTAMPS
  if (cfg_.scaled_window_needs_timestamps && !ts_on_)
    most = 65535; // no PAWS: no window that could wrap the sequence space in time
#endif
  return std::min(most, cfg_.largest_window);
}

void connection::start_receiving(seq first, time::instant now) noexcept {
  rx_.start(first);
  window_ = io::receive_window(first.v, now,
                               std::min(largest_window(), io::receive_window::first_window));
}

void connection::open_from_cookie(const segment& syn, const segment& ack, time::instant now,
                                  std::uint32_t ts_offset) noexcept {
  open_passive(syn, ack.acknowledgment - 1, now, ts_offset);
  snd_max_ = iss_ + 1; // the SYN-ACK went, statelessly (the ACK moves SND.UNA and SND.NXT)
#if VTR_TCP_TIMESTAMPS
  ts_rtt_seq_ = snd_max_; // its echoed TSval carried options: no sample from it
#endif
  on_segment(ack, now);
}

namespace {
// The options in a cookie SYN-ACK's TSval (unused without timestamps).
[[maybe_unused]] constexpr std::uint32_t cookie_opt_mask = (1u << 6) - 1;
[[maybe_unused]] constexpr std::uint32_t cookie_sack = 1u << 4, cookie_ecn = 1u << 5;
} // namespace

std::uint8_t cookie_mss_index(const segment& syn) noexcept {
  // None: 536 (RFC 9293 3.7.1's default), index 1. A value below 536 gets index 0, 64:
  // never more than the peer allowed (an ordinary connection honors it down to
  // `config::min_mss`, 64 by default, and raises a smaller one; so does this one).
  if (syn.mss == 0)
    return 1;
  const std::uint16_t m = syn.mss;
  std::uint8_t i = 0;
  while (i + 1 < 8 && cookie_mss_values[i + 1] <= m)
    ++i;
  return i;
}

segment cookie_syn_ack(const segment& syn, seq cookie, const config& cfg, time::instant now,
                       std::uint32_t ts_offset) noexcept {
  segment o;
  o.flags = flag::syn | flag::ack;
  o.sequence = cookie;
  o.acknowledgment = syn.sequence + 1;
  o.window = static_cast<std::uint16_t>(std::min<std::uint32_t>(cfg.largest_window, 65535));
  o.mss = cfg.mss;
#if VTR_TCP_TIMESTAMPS
  if (cfg.timestamps && syn.has_ts) {
    std::uint32_t opt = 0;
    if (cfg.window_scaling && syn.wscale >= 0) {
      o.wscale = static_cast<std::int8_t>(window_shift_for(cfg.largest_window));
      opt |= static_cast<std::uint32_t>(std::min<int>(syn.wscale, max_window_shift)) + 1;
    }
#if VTR_TCP_SACK
    if (cfg.sack && syn.sack_permitted) {
      o.sack_permitted = true;
      opt |= cookie_sack;
    }
#endif
#if VTR_TCP_ECN
    if (cfg.ecn != config::ecn_use::off && syn.has(flag::ece) && syn.has(flag::cwr)) {
      o.flags |= flag::ece;
      opt |= cookie_ecn;
    }
#endif
    const std::uint32_t clock = static_cast<std::uint32_t>(now.ns / 1'000'000) + ts_offset;
    std::uint32_t v = (clock & ~cookie_opt_mask) | opt;
    if (v - clock - 1 < 0x80000000u) // ahead of the clock (modular): a step back
      v -= cookie_opt_mask + 1;
    o.has_ts = true;
    o.tsval = v;
    o.tsecr = syn.tsval;
  }
#else
  (void)now;
  (void)ts_offset;
#endif
  return o;
}

segment cookie_syn(const segment& ack, std::uint8_t mss_index) noexcept {
  segment s;
  s.flags = flag::syn;
  s.sequence = ack.sequence - 1;
  s.mss = cookie_mss_values[mss_index & 7];
  s.window = ack.window; // unscaled, as a SYN's
#if VTR_TCP_TIMESTAMPS
  if (ack.has_ts) {
    const std::uint32_t opt = ack.tsecr & cookie_opt_mask;
    s.has_ts = true;
    s.tsval = ack.tsval;
    if ((opt & 15) != 0)
      s.wscale = static_cast<std::int8_t>((opt & 15) - 1);
#if VTR_TCP_SACK
    s.sack_permitted = (opt & cookie_sack) != 0;
#endif
#if VTR_TCP_ECN
    if (opt & cookie_ecn)
      s.flags |= flag::ece | flag::cwr;
#endif
  }
#endif
  return s;
}

void connection::mark_urgent() noexcept {
  if (tx_.size() == 0)
    return;
  snd_up_ = data_end();
  snd_urgent_ = true;
}

std::optional<std::size_t> connection::urgent_offset() const noexcept {
  if (!rcv_urgent_ || rcv_up_ <= rx_.begin())
    return std::nullopt;
  return static_cast<std::size_t>(rcv_up_ - rx_.begin());
}

bool connection::can_write() const noexcept {
  if (fin_queued_ || error_)
    return false;
  return state_ == state::established || state_ == state::close_wait || state_ == state::syn_sent ||
         state_ == state::syn_received;
}

void connection::enter_closed(std::optional<io::error> e) noexcept {
  state_ = state::closed;
  if (e && !error_)
    error_ = e;
  stop_timers();
}

void connection::enter_time_wait(time::instant now) noexcept {
  state_ = state::time_wait;
  stop_timers();
  time_wait_deadline_ = now + cfg_.time_wait;
}

bool connection::on_icmp_error(io::error e, bool hard, seq quoted) noexcept {
  if (state_ == state::closed || state_ == state::time_wait)
    return false;
  if (!(snd_una_ <= quoted && quoted < snd_max_))
    return false; // RFC 5927 4.1: not a segment in flight
  if (hard && state_ == state::syn_sent) {
    enter_closed(e);
    return true;
  }
  soft_error_ = e;
  return true;
}

void connection::set_path_mtu(std::uint16_t mtu) noexcept {
  // The floor: 536 (RFC 1122 3.3.3: every host takes 576 bytes; an ICMP message cannot
  // talk us lower). On an interface under 576 the negotiated MSS, never above
  // `config::mss`, is the smaller anyway (RFC 9293 3.7.1's MMS_S).
  constexpr std::uint16_t min_mss = 536;
  const std::uint16_t path = std::max<std::uint16_t>(mtu > 40 ? mtu - 40 : 0, min_mss);
  mss_path_ = path;
  on_mss_limit_changed();
}

void connection::set_link_mtu(std::uint16_t mtu) noexcept {
  mss_link_ = mtu > 40 ? static_cast<std::uint16_t>(mtu - 40) : 1;
  on_mss_limit_changed();
}

void connection::on_mss_limit_changed() noexcept {
  const std::uint16_t was = mss_;
  if (state_ == state::closed || state_ == state::syn_sent || state_ == state::syn_received)
    return; // applied when the MSS is negotiated
  update_mss();
  if (mss_ < was) {
    ++stats_.mss_decreases;
    cc_.on_mss_decrease(was, mss_);
    if (snd_nxt_ != snd_una_ && snd_una_ < data_end()) {
      // The oversized segments were dropped on the path: send them again now, resized.
      snd_nxt_ = snd_una_;
      rtt_active_ = false; // Karn
    }
  }
}

std::size_t connection::read(std::span<std::byte> out) noexcept {
  const std::size_t n = rx_.read(out);
  if (n != 0)
    note_read();
  return n;
}

// The window is settled here and not with the next segment: what most_unread() says rests on it,
// and a wait that was told so must not see it shrink. A quiet peer is known by it, too.
void connection::consume(std::size_t bytes, time::instant now) noexcept {
  VTR_ASSERT(bytes <= rx_.size()); // more was consumed than data() shows
  rx_.consume(static_cast<std::uint32_t>(bytes));
  note_read();
  open_window(now);
}

lease connection::take(std::size_t bytes, time::instant now) noexcept {
  VTR_ASSERT(bytes <= rx_.size()); // more was taken than data() shows
  lease given = rx_.take(static_cast<std::uint32_t>(bytes));
  note_read();
  open_window(now);
  return given;
}

void connection::note_read() noexcept {
  was_read_ = true;
  if (rcv_urgent_ && rx_.begin() >= rcv_up_)
    rcv_urgent_ = false;
}

// What a write leaves of the promises: its own bytes added, or none.
void connection::note_write(std::size_t taken, bool more) noexcept {
  promised_ =
      more ? static_cast<std::uint16_t>(std::min<std::size_t>(promised_ + taken, 65535)) : 0;
}

std::size_t connection::write(std::span<const std::byte> in, bool more) noexcept {
  if (!can_write())
    return 0;
  const std::size_t taken = tx_.push(in);
  note_write(taken, more);
  return taken;
}

bool connection::write_external(std::span<const std::byte> in, std::uint16_t token,
                                bool more) noexcept {
  if (!can_write() || !tx_.push_external(in, token))
    return false;
  note_write(in.size(), more);
  return true;
}

void connection::shutdown_write() noexcept {
  if (fin_queued_)
    return;
  fin_queued_ = true;
  switch (state_) {
  case state::established:
    state_ = state::fin_wait_1;
    break;
  case state::close_wait:
    state_ = state::last_ack;
    break;
  case state::syn_sent:
    enter_closed(std::nullopt);
    break;
  default:
    break;
  }
}

void connection::orphan(time::instant now) noexcept {
  if (unread()) {
    abort(); // unread in-order or out-of-order data is lost at application CLOSE
    drop_unread();
    return;
  }
  orphaned_ = true;
  if (state_ == state::fin_wait_2 && time_wait_deadline_ == time::instant::max())
    enter_orphan_wait(now);
}

void connection::enter_orphan_wait(time::instant now) noexcept {
  time_wait_deadline_ = now + cfg_.orphan_fin_timeout;
  keepalive_deadline_ = time::instant::max(); // this limit ends it; it is not probed
}

void connection::abort() noexcept {
  const bool synchronized =
      state_ != state::closed && state_ != state::syn_sent && state_ != state::time_wait;
  enter_closed(io::error::connection_aborted);
  if (synchronized) // else a reset already owed (a timeout's, an earlier abort's) still goes
    rst_now_ = true;
  tx_.clear();
  sink_ = {};
  sunk_ = 0;
}

} // namespace VTR_TCP_ABI
} // namespace vtr::tcp
