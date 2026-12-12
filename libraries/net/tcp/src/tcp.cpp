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
  return i >= buf_.size() ? i - buf_.size() : i;
}

std::size_t byte_ring::write_at(std::size_t off, std::span<const std::byte> d) noexcept {
  if (off >= buf_.size())
    return 0;
  std::size_t n = std::min(d.size(), buf_.size() - off);
  std::size_t pos = wrap(head_ + off);
  std::size_t first = std::min(n, buf_.size() - pos);
  std::memcpy(buf_.data() + pos, d.data(), first);
  std::memcpy(buf_.data(), d.data() + first, n - first);
  return n;
}

std::size_t byte_ring::peek(std::size_t off, std::span<std::byte> out) const noexcept {
  if (off >= size_)
    return 0;
  std::size_t n = std::min(out.size(), size_ - off);
  std::size_t pos = wrap(head_ + off);
  std::size_t first = std::min(n, buf_.size() - pos);
  std::memcpy(out.data(), buf_.data() + pos, first);
  std::memcpy(out.data() + first, buf_.data(), n - first);
  return n;
}

void byte_ring::consume(std::size_t n) noexcept {
  n = std::min(n, size_);
  if (buf_.empty())
    return;
  head_ = wrap(head_ + n);
  size_ -= n;
  // The head is never reset when empty: out-of-order bytes may already sit past it.
}

// --- connection -------------------------------------------------------------------------------

void connection::reset(std::span<std::byte> rx, std::span<std::byte> tx, const config& cfg,
                       challenge_limiter* limiter) noexcept {
  this->~connection();
  new (this) connection();
  cfg_ = cfg;
  limiter_ = limiter;
  rx_ = byte_ring(rx);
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
#endif
  irs_ = syn.sequence;
  rcv_nxt_ = syn.sequence + 1;
  rcv_read_ = rcv_nxt_;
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
    rcv_shift_ = wanted_shift();
  }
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

void connection::rtt_sample(time::duration r) noexcept {
  if (!have_rtt_) {
    srtt_ = r;
    rttvar_ = time::duration{r.ns / 2};
    have_rtt_ = true;
  } else {
    const std::int64_t diff = srtt_.ns > r.ns ? srtt_.ns - r.ns : r.ns - srtt_.ns;
    rttvar_ = time::duration{(3 * rttvar_.ns + diff) / 4};
    srtt_ = time::duration{(7 * srtt_.ns + r.ns) / 8};
  }
  rto_ = std::clamp(srtt_ + std::max(time::milliseconds(1), time::duration{4 * rttvar_.ns}),
                    cfg_.rto_min, cfg_.rto_max);
  stats_.srtt = srtt_;
  stats_.rto = rto_;
}

#if VTR_TCP_TIMESTAMPS
bool connection::timestamps_check(const segment& s, time::instant now) noexcept {
  if (!ts_on_ || s.has(flag::rst)) // a RST is processed without them (3.2, 5.3)
    return true;
  if (!s.has_ts) { // once negotiated, every other segment carries them (3.2: SHOULD drop)
    ++stats_.ts_missing;
    return false;
  }
  // R1, PAWS: a TSval older than TS.Recent is an old duplicate, unless TS.Recent is
  // more than 24 days old (5.5: the peer's clock may have wrapped its sign bit since).
  if (static_cast<std::int32_t>(s.tsval - ts_recent_) < 0 &&
      now - ts_recent_at_ <= time::seconds(24LL * 24 * 3600)) {
    ++stats_.paws_rejected;
    return false;
  }
  return true;
}
#endif

std::uint8_t window_shift_for(std::size_t rx_capacity) noexcept {
  std::uint8_t sh = 0;
  while (sh < max_window_shift && (rx_capacity >> sh) > 65535)
    ++sh;
  return sh;
}

std::uint8_t connection::wanted_shift() const noexcept { return window_shift_for(rx_.capacity()); }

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

segment cookie_syn_ack(const segment& syn, seq cookie, const config& cfg, std::size_t rx_capacity,
                       time::instant now, std::uint32_t ts_offset) noexcept {
  segment o;
  o.flags = flag::syn | flag::ack;
  o.sequence = cookie;
  o.acknowledgment = syn.sequence + 1;
  o.window = static_cast<std::uint16_t>(std::min<std::size_t>(rx_capacity, 65535));
  o.mss = cfg.mss;
#if VTR_TCP_TIMESTAMPS
  if (cfg.timestamps && syn.has_ts) {
    std::uint32_t opt = 0;
    if (cfg.window_scaling && syn.wscale >= 0) {
      o.wscale = static_cast<std::int8_t>(window_shift_for(rx_capacity));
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

std::uint32_t connection::receive_window() const noexcept {
  std::size_t cap = std::size_t{65535} << rcv_shift_;
#if VTR_TCP_TIMESTAMPS
  if (cfg_.scaled_window_needs_timestamps && !ts_on_)
    cap = 65535; // no PAWS: no window that could wrap the sequence space in time
#endif
  return static_cast<std::uint32_t>(std::min<std::size_t>(rx_.free(), cap));
}

std::uint16_t connection::window_field() const noexcept {
  return static_cast<std::uint16_t>(std::min<std::uint32_t>(receive_window() >> rcv_shift_, 65535));
}

void connection::note_activity(time::instant now) noexcept {
  keepalive_sent_ = 0;
  // Armed from the handshake on (callers may run before the move to ESTABLISHED); the
  // timer only probes in ESTABLISHED and CLOSE-WAIT.
  if (cfg_.keepalive && (state_ == state::established || state_ == state::close_wait ||
                         state_ == state::syn_received || state_ == state::syn_sent))
    keepalive_deadline_ = now + cfg_.keepalive_idle;
}

void connection::set_keepalive(bool on, time::instant now) noexcept {
  cfg_.keepalive = on;
  keepalive_deadline_ = time::instant::max();
  note_activity(now);
}

void connection::challenge(time::instant now) noexcept {
  if (limiter_ && !limiter_->allow(now)) {
    ++stats_.challenge_acks_suppressed;
    return;
  }
  ++stats_.challenge_acks;
  ack_now_ = true;
}

void connection::mark_urgent() noexcept {
  if (tx_.size() == 0)
    return;
  snd_up_ = data_end();
  snd_urgent_ = true;
}

std::optional<std::size_t> connection::urgent_offset() const noexcept {
  if (!rcv_urgent_ || rcv_up_ <= rcv_read_)
    return std::nullopt;
  return static_cast<std::size_t>(rcv_up_ - rcv_read_);
}

bool connection::can_write() const noexcept {
  if (fin_queued_ || error_)
    return false;
  return state_ == state::established || state_ == state::close_wait || state_ == state::syn_sent ||
         state_ == state::syn_received;
}

bool connection::acceptable(const segment& s) const noexcept {
  const std::uint32_t len = s.length();
  const std::uint32_t wnd = receive_window();
  if (len == 0)
    return wnd == 0 ? s.sequence == rcv_nxt_ : in_range(s.sequence, rcv_nxt_, rcv_nxt_ + wnd);
  if (wnd == 0)
    return false;
  return in_range(s.sequence, rcv_nxt_, rcv_nxt_ + wnd) ||
         in_range(s.sequence + (len - 1), rcv_nxt_, rcv_nxt_ + wnd);
}

void connection::enter_closed(std::optional<io::error> e) noexcept {
  state_ = state::closed;
  if (e && !error_)
    error_ = e;
  rto_deadline_ = persist_deadline_ = time_wait_deadline_ = time::instant::max();
  delack_deadline_ = keepalive_deadline_ = time::instant::max();
#if VTR_TCP_PACING
  pace_deadline_ = time::instant::max();
#endif
}

void connection::enter_time_wait(time::instant now) noexcept {
  state_ = state::time_wait;
  rto_deadline_ = persist_deadline_ = time::instant::max();
  delack_deadline_ = keepalive_deadline_ = time::instant::max();
#if VTR_TCP_PACING
  pace_deadline_ = time::instant::max();
#endif
  time_wait_deadline_ = now + cfg_.time_wait;
}

void connection::reset_bare(seq s) noexcept {
  rst_bare_ = true;
  rst_seq_ = s;
}

void connection::arm_rto(time::instant now) noexcept {
  if (rto_deadline_ == time::instant::max())
    rto_deadline_ = now + rto_;
}

void connection::on_segment(const segment& s, time::instant now) noexcept {
  ++stats_.segments_in;
  if (state_ == state::closed)
    return;

  if (state_ == state::syn_sent) {
    const bool ack_ok = s.has(flag::ack) && s.acknowledgment > iss_ && s.acknowledgment <= snd_max_;
    if (s.has(flag::ack) && !ack_ok) {
      if (!s.has(flag::rst))
        reset_bare(s.acknowledgment); // RFC 9293 3.10.7.3
      return;
    }
    if (s.has(flag::rst)) {
      if (ack_ok)
        enter_closed(io::error::connection_refused);
      return;
    }
    if (!s.has(flag::syn))
      return;
    irs_ = s.sequence;
    rcv_nxt_ = s.sequence + 1;
    rcv_read_ = rcv_nxt_;
#if VTR_TCP_TIMESTAMPS
    // Both SYNs carried timestamps: on (RFC 7323 3.2); TS.Recent from the peer's SYN.
    ts_on_ = ts_offered_ && s.has_ts;
    ts_offered_ = ts_on_; // a SYN-ACK of a simultaneous open carries them only if on
    if (ts_on_) {
      ts_recent_ = s.tsval;
      ts_recent_at_ = now;
    }
#endif
#if VTR_TCP_SACK
    sack_on_ = sack_offered_ && s.sack_permitted; // both SYNs permitted it (RFC 2018 2)
    sack_offered_ = sack_on_;
#endif
#if VTR_TCP_ECN
    // On only for an ECN-setup SYN-ACK: ECE without CWR (RFC 3168 6.1.1). A simultaneous
    // open (a SYN without ACK) leaves it off.
    ecn_on_ = ecn_offered_ && ack_ok && s.has(flag::ece) && !s.has(flag::cwr);
    ecn_offered_ = false;
#endif
    if (s.mss)
      mss_negotiated_ = std::clamp(s.mss, std::min(cfg_.min_mss, cfg_.mss), cfg_.mss);
    update_mss();
    if (ws_offered_ && s.wscale >= 0) { // both sides offered: scaling is on (RFC 7323 2.2)
      snd_shift_ = static_cast<std::uint8_t>(s.wscale);
      rcv_shift_ = wanted_shift();
    } else {
      ws_offered_ = false;
      snd_shift_ = rcv_shift_ = 0;
    }
    cc_.init(mss_, cfg_.initial_window);
    note_activity(now);
    if (ack_ok) {
      snd_una_ = s.acknowledgment;
      if (snd_nxt_ < snd_una_)
        snd_nxt_ = snd_una_;
      snd_wnd_ = s.window; // never scaled in a SYN
      max_snd_wnd_ = snd_wnd_;
      snd_wl1_ = s.sequence;
      snd_wl2_ = s.acknowledgment;
      rto_deadline_ = time::instant::max();
      retries_ = 0;
      if (rtt_active_) {
        rtt_active_ = false;
        have_rtt_ = false; // the first sample sets SRTT (RFC 6298 2.2)
        rtt_sample(now - rtt_start_);
      }
      after_handshake_timeout();
      state_ = state::established;
      established_once_ = true;
      if (fin_queued_)
        state_ = state::fin_wait_1;
    } else {
      state_ = state::syn_received; // simultaneous open: resend SYN as SYN-ACK
      snd_nxt_ = iss_;
    }
    ack_now_ = true;
    return;
  }

  // Synchronized states (and SYN-RECEIVED).
  // The peer's SYN again in SYN-RECEIVED: our SYN-ACK was lost, so send it again. This
  // comes before the acceptability test, which a SYN at IRS (below RCV.NXT) always fails:
  // a bare ACK in its place is dropped by a peer in SYN-SENT.
  if (state_ == state::syn_received && s.has(flag::syn) && !s.has(flag::rst) && !s.has(flag::ack) &&
      s.sequence + 1 == rcv_nxt_) {
    snd_nxt_ = iss_;
    return;
  }
#if VTR_TCP_TIMESTAMPS
  // RFC 7323 5.3 R1, before the acceptability test: an old duplicate is answered with an
  // ACK and dropped; a segment without timestamps on a connection that has them is
  // dropped silently (3.2).
  if (!timestamps_check(s, now)) {
    if (s.has_ts) {
      ack_now_ = true;
#if VTR_TCP_SACK
      note_old_duplicate(s);
#endif
    }
    return;
  }
#endif
  bool ok = acceptable(s);
  const bool zero_window_ack_only = !ok && receive_window() == 0 && s.sequence == rcv_nxt_;
  if (!ok && !zero_window_ack_only) {
    if (!s.has(flag::rst)) {
      ack_now_ = true;
#if VTR_TCP_SACK
      note_old_duplicate(s);
#endif
      if (state_ == state::time_wait && s.has(flag::fin))
        time_wait_deadline_ = now + cfg_.time_wait;
    }
    return;
  }
#if VTR_TCP_TIMESTAMPS
  // RFC 7323 4.3: TS.Recent follows the segment that the ACK we last sent covers, so the
  // echo measures the RTT including any delay of our ACK and a delayed ACK echoes the
  // earliest segment it acknowledges.
  if (ts_on_ && !s.has(flag::rst) && static_cast<std::int32_t>(s.tsval - ts_recent_) >= 0 &&
      s.sequence <= last_ack_sent_) {
    ts_recent_ = s.tsval;
    ts_recent_at_ = now;
  }
#endif
  if (s.has(flag::rst)) {
    if (s.sequence == rcv_nxt_) {
      enter_closed(state_ == state::syn_received && !established_once_
                       ? io::error::connection_refused
                       : io::error::connection_reset);
    } else {
      challenge(now); // RFC 5961 3.2
    }
    return;
  }
  if (s.has(flag::syn)) {
    challenge(now); // RFC 5961 4.2 (a retransmitted SYN in SYN-RECEIVED is handled above)
    return;
  }
  if (!s.has(flag::ack))
    return;
#if VTR_TCP_ECN
  // RFC 3168 6.1.3: after a CE mark, every ACK carries ECE until a segment with CWR
  // arrives (a CE on that segment starts it again). The first is sent at once.
  if (ecn_on_) {
    if (s.has(flag::cwr))
      ece_pending_ = false;
    if (s.ecn == ecn::ce) {
      ++stats_.ecn_ce_received;
      if (!ece_pending_)
        ack_now_ = true;
      ece_pending_ = true;
    }
  }
#endif
  note_activity(now);
  if (!process_ack(s, now))
    return;
  if (state_ == state::closed || state_ == state::syn_received)
    return;
  if (zero_window_ack_only) {
    if (!(s.payload.empty() && s.has(flag::fin))) {
      note_urgent(s); // RFC 9293 MUST-66: URG is processed even with a zero window
      // Data we have no room for (a window probe) is answered at once with the current
      // window (RFC 9293 3.10.7.4, RFC 1122 4.2.2.17), so the peer keeps probing rather
      // than counting its probes unanswered.
      if (!s.payload.empty())
        ack_now_ = true;
      return;
    }
    // A FIN without data needs no buffer space: accept it, as Linux does, rather than
    // leave the peer retransmitting it until the window opens.
  }
  process_data(s, now);
  if (state_ == state::time_wait && s.has(flag::fin)) {
    ack_now_ = true;
    time_wait_deadline_ = now + cfg_.time_wait;
  }
  if (fin_received_ && state_ != state::time_wait && state_ != state::close_wait &&
      state_ != state::last_ack && state_ != state::closing) {
    // FIN accepted during this segment: move along.
    if (state_ == state::established)
      state_ = state::close_wait;
    else if (state_ == state::fin_wait_1)
      state_ = state::closing;
    else if (state_ == state::fin_wait_2)
      enter_time_wait(now);
  }
}

// RFC 6298 5.7: a SYN (or SYN-ACK) that timed out leaves no RTT sample (Karn) and a
// backed-off RTO; when data transmission begins, the RTO is re-initialized to 3 s if the
// initial RTO was shorter.
void connection::after_handshake_timeout() noexcept {
  if (!syn_timed_out_)
    return;
  syn_timed_out_ = false;
  cc_.init(mss_, 1); // RFC 5681 3.1: one segment after a lost SYN or SYN-ACK
  if (!have_rtt_ && cfg_.rto_initial < time::seconds(3)) {
    rto_ = time::seconds(3);
    stats_.rto = rto_;
  }
}

bool connection::process_ack(const segment& s, time::instant now) noexcept {
  const seq a = s.acknowledgment;
  if (state_ == state::syn_received) {
    if (!(snd_una_ < a && a <= snd_max_)) {
      reset_bare(a); // RFC 9293 3.10.7.4; the connection stays in SYN-RECEIVED
      return false;
    }
    state_ = state::established;
    established_once_ = true;
    if (fin_queued_)
      state_ = state::fin_wait_1;
  }
  // RFC 5961 5.2: acceptable ACKs lie in [SND.UNA - MAX.SND.WND, SND.NXT]; anything else
  // (including RFC 9293's "ACK of something not yet sent") is dropped with a challenge ACK.
  if (a > snd_max_ || a < snd_una_ - max_snd_wnd_) {
    challenge(now);
    return false;
  }
  [[maybe_unused]] const std::uint32_t flight_before = flight();
  [[maybe_unused]] const seq una_before = snd_una_;
#if VTR_TCP_RACK
  if (rack_on()) // before the scoreboard takes this ACK's blocks: what is newly delivered
    rack_on_ack(s, snd_una_, now);
#endif
#if VTR_TCP_SACK
  if (sack_on_)
    sack_update(s);
#endif
  [[maybe_unused]] bool echo = false;
#if VTR_TCP_ECN
  // An ECN echo (RFC 3168 6.1.2): the window is halved as for a loss, once a window (a
  // loss already cut it while in recovery, and a timeout, until what it found outstanding
  // is acknowledged), and our next new data says so with CWR. An ACK carrying ECE grows
  // nothing, cut or not.
  if (ecn_on_ && s.has(flag::ece)) {
    echo = true;
    if (a >= ecn_recover_) {
      if (!in_recovery_) {
        cc_.on_congestion_echo(flight(), mss_);
        ++stats_.ecn_reductions;
      }
      ecn_note_cut();
      cwr_pending_ = true;
    }
  }
#endif
  const std::uint32_t seg_wnd = std::uint32_t{s.window} << snd_shift_;
  const bool window_changed = seg_wnd != snd_wnd_;
  // cwnd grows only while it limits the sender: the flight this ACK answers is at least
  // half of it (RFC 7661 4's validated window; RFC 5681 2.1 leaves the check open). A
  // sender limited by its application or the peer's window would otherwise grow cwnd
  // without bound.
  const bool cwnd_limited = 2 * std::uint64_t{flight()} >= cc_.window();
  if (a > snd_una_) {
    // The SYN's sequence number is not data: its ACK grows no window (RFC 5681 3.1).
    const std::uint32_t acked = static_cast<std::uint32_t>(a - snd_una_) - (snd_una_ == iss_);
    // Data bytes acknowledged.
    seq data_ack = a > data_end() ? data_end() : a;
    if (data_ack > data_seq_) {
      const auto n = static_cast<std::uint32_t>(data_ack - data_seq_);
      tx_.consume(n);
      data_seq_ += n;
    }
    snd_una_ = a;
    if (snd_nxt_ < snd_una_)
      snd_nxt_ = snd_una_;
    if (rtt_active_ && a > rtt_seq_) {
      rtt_active_ = false;
      rtt_sample(now - rtt_start_);
#if VTR_TCP_TIMESTAMPS
      ts_rtt_seq_ = snd_max_;
    } else if (ts_on_ && s.tsecr != 0 && a > ts_rtt_seq_) {
      // No timed segment (Karn's rule stopped the timer on a retransmission, or none was
      // timed): the echoed timestamp names the transmission it answers, so it gives a
      // sample anyway (RFC 7323 4.1), once a window, at the clock's 1 ms resolution.
      const auto ms = static_cast<std::int32_t>(ts_clock(now) - s.tsecr);
      if (ms >= 0) {
        rtt_sample(time::milliseconds(ms));
        ts_rtt_seq_ = snd_max_;
      }
#endif
    }
    after_handshake_timeout();
    retries_ = 0;
    rto_deadline_ = flight() == 0 ? time::instant::max() : now + rto_;
    if (in_recovery_) {
      if (a >= recover_) {
        in_recovery_ = false;
        cc_.on_recovery_exit();
      } else {
        retransmit_one_ = true; // NewReno partial ACK (RFC 6582 3.2 step 5)
        cc_.on_partial_ack(acked, mss_);
      }
    } else if (acked > 0 && cwnd_limited && !echo) {
      cc_.on_ack(acked, mss_, max_snd_wnd_, now, srtt_);
    }
    dup_acks_ = 0;
  } else if (a == snd_una_ && s.payload.empty() && !s.has(flag::syn) && !s.has(flag::fin) &&
             !window_changed && seg_wnd > 0 && flight() > 0) {
    // A zero window's ACK (a refused probe) is no sign of loss and counts as no duplicate.
    ++stats_.dup_acks;
    if (++dup_acks_ == 1)
      flight_at_dup_ = flight();
    // After a timeout, duplicate ACKs below `recover` come from the go-back-N
    // retransmissions and start no fast retransmit (RFC 6582 3.2 step 2).
    bool lost = dup_acks_ == 3;
    bool clocked = dup_acks_ > 3;
#if VTR_TCP_SACK
    // RFC 6675 5: with SACK, loss is also declared once more than two segments' worth
    // above SND.UNA has been SACKed (IsLost), and every duplicate ACK in recovery clocks
    // out a segment: the next lost hole if there is one, else (by inflation) new data.
    if (sack_on_) {
      lost = lost || sack_lost(snd_una_);
      clocked = true;
    }
#endif
    if (lost && !in_recovery_ && a >= recover_) {
      enter_recovery();
    } else if (clocked && in_recovery_) {
#if VTR_TCP_SACK
      if (sack_on_ && next_hole(rxt_next_, now).second > 0)
        retransmit_one_ = true; // a hole goes in the place of new data: no inflation
      else
#endif
        cc_.on_dup_ack_in_recovery(mss_, max_snd_wnd_);
    }
  }
#if VTR_TCP_RACK
  if (rack_on()) {
    // A tail loss probe's episode (RFC 8985 7.4.2, TLP_process_ack), once its sequence is
    // acknowledged: a probe of new data, or one reported as a duplicate (a D-SACK, RFC
    // 2883, ending at the probe's end; it lies at or below the ACK since the ACK covers
    // that end), repaired nothing. An ACK past the probe without one: the probe repaired
    // a loss, and the window is cut as for one. An ACK of exactly the probe's end may be
    // the original's, merely late (the receiver has not seen the probe yet): the episode
    // waits for the next ACK, ending without a cut on a duplicate ACK with no SACK
    // blocks (both arrived; the receiver reports no D-SACK).
    if (tlp_out_ && a >= tlp_end_) {
      bool dsack = false;
      for (unsigned b = 0; b < s.sack_count; ++b)
        dsack |= s.sack[b].end == tlp_end_ && s.sack[b].begin < s.sack[b].end;
      if (!tlp_retx_ || dsack) {
        tlp_out_ = false;
      } else if (a > tlp_end_) {
        tlp_out_ = false;
        cc_.on_congestion_echo(flight_before, mss_);
        ++stats_.tlp_recoveries;
      } else if (a == una_before && s.sack_count == 0 && s.payload.empty()) {
        tlp_out_ = false;
      }
    }
    // RACK found a loss on this ACK (RFC 8985 6.2 step 5): recovery, as for three
    // duplicates.
    if (!in_recovery_ && a >= recover_ && flight() > 0) {
      const auto [at, n] = next_hole(snd_una_, now);
      if (n > 0) {
        const bool by_rack = rack_lost(at, now);
        enter_recovery();
        if (by_rack)
          ++stats_.rack_recoveries;
      }
    } else if (in_recovery_ && next_hole(rxt_next_, now).second > 0) {
      retransmit_one_ = true; // a resent hole lost again, or a hole any ACK showed lost
    }
  }
#endif
  // The peer answers: a zero window held open this way stays open (RFC 1122 4.2.2.17).
  probes_unanswered_ = 0;
  // Window update (RFC 9293 3.10.7.4).
  if (snd_wl1_ < s.sequence || (snd_wl1_ == s.sequence && snd_wl2_ <= a)) {
    // Reopened with a probe unacknowledged: the probe byte goes again with what follows it,
    // and a FIN sent as the probe goes again under the RTO (no timer guards it otherwise:
    // a lost one left the connection in FIN-WAIT-1 for good; M3 review M3N-1).
    if (snd_wnd_ == 0 && seg_wnd > 0 && snd_nxt_ > snd_una_ &&
        (snd_una_ < data_end() || (fin_sent_ && snd_una_ == data_end())))
      snd_nxt_ = snd_una_;
    snd_wnd_ = seg_wnd;
    max_snd_wnd_ = std::max(max_snd_wnd_, snd_wnd_);
    snd_wl1_ = s.sequence;
    snd_wl2_ = a;
    if (snd_wnd_ > 0) {
      persist_deadline_ = time::instant::max();
      persist_backoff_ = 0;
    }
  }
  // A closed window with data or a FIN outstanding (a probe, or segments the peer shrank
  // its window under) goes to the persist timer: they are resent from SND.UNA once the
  // window opens, and the RTO, which would count the peer's refusals as losses, stops.
  if (snd_wnd_ == 0 && snd_nxt_ > snd_una_ &&
      (snd_una_ < data_end() || (fin_sent_ && snd_una_ == data_end()))) {
    snd_nxt_ = snd_una_;
    rto_deadline_ = time::instant::max();
    retries_ = 0;
    rtt_active_ = false;
  }
#if VTR_TCP_RACK
  if (rack_on()) { // after the window and the RTO are settled
    rack_arm(now);
    tlp_arm(now);
  }
#endif
  // FIN acknowledged?
  const bool fin_acked = fin_sent_ && snd_una_ == data_end() + 1;
  if (fin_acked) {
    if (state_ == state::fin_wait_1) {
      state_ = state::fin_wait_2;
      if (orphaned_)
        time_wait_deadline_ = now + cfg_.orphan_fin_timeout;
    } else if (state_ == state::closing)
      enter_time_wait(now);
    else if (state_ == state::last_ack)
      enter_closed(std::nullopt);
  }
  // Urgent data we sent is acknowledged: stop flagging segments.
  if (snd_urgent_ && snd_una_ >= snd_up_)
    snd_urgent_ = false;
  return true;
}

void connection::on_data_received(bool full_sized, bool immediate, time::instant now) noexcept {
  if (immediate || cfg_.quickack) {
    ack_now_ = true;
    return;
  }
  if (full_sized && ++unacked_segments_ >= 2) {
    ack_now_ = true; // at least every second full-sized segment (RFC 5681 4.2)
    return;
  }
  if (delack_deadline_ == time::instant::max()) {
    delack_deadline_ = now + cfg_.delayed_ack;
    ++stats_.delayed_acks;
  }
}

void connection::note_urgent(const segment& s) noexcept {
  if (!s.has(flag::urg) ||
      (state_ != state::established && state_ != state::fin_wait_1 && state_ != state::fin_wait_2))
    return;
  // RFC 9293 3.10.7.4: RCV.UP <- max(RCV.UP, SEG.UP); data stays inline (RFC 6093).
  const seq up = s.sequence + s.urgent;
  if (!rcv_urgent_ || up > rcv_up_) {
    rcv_up_ = up;
    rcv_urgent_ = true;
    ++stats_.urgent_marks;
  }
}

// Records buffered out-of-order data. Ranges that touch or overlap it are absorbed (all of
// them: one segment can bridge two). When the set is full the ranges nearest rcv_nxt are
// kept, since they are delivered first: the farthest gives way, or the new range is not
// tracked if it is the farthest; with SACK the new range is never tracked (no reported
// range is forgotten, track_range). Untracked bytes stay in the ring but count for nothing;
// the peer sends them again and in-order data overwrites them.
void connection::erase_range(unsigned i) noexcept {
  for (; i + 1 < range_count_; ++i) // keeps the recency order
    ranges_[i] = ranges_[i + 1];
  --range_count_;
}

// The merged range goes last: the most recently updated, which SACK reports first.
void connection::track_range(range r) noexcept {
  for (unsigned i = 0; i < range_count_;) {
    if (r.begin <= ranges_[i].end && ranges_[i].begin <= r.end) {
      r.begin = std::min(r.begin, ranges_[i].begin);
      r.end = std::max(r.end, ranges_[i].end);
      erase_range(i);
      continue;
    }
    ++i;
  }
  if (range_count_ < max_ranges) {
    ranges_[range_count_++] = r;
    return;
  }
  unsigned far = 0;
  for (unsigned i = 1; i < range_count_; ++i)
    if (ranges_[i].begin > ranges_[far].begin)
      far = i;
  ++stats_.ranges_dropped; // one range's data forgotten either way
#if VTR_TCP_SACK
  // With SACK every range has been reported: forgetting one would be reneging (RFC 2018
  // 8), and the sender, which keeps SACKed data SACKed, would resend it only after its
  // RTO. The new data is forgotten instead: never SACKed, it is resent as a hole.
  if (sack_on_)
    return;
#endif
  if (r.begin < ranges_[far].begin) {
    erase_range(far);
    ranges_[range_count_++] = r;
  }
}

std::uint32_t connection::payload_max() const noexcept {
#if VTR_TCP_SACK
  if (const unsigned blocks = sack_blocks(); blocks > 0)
    return mss_ > 4 + 8 * blocks + 64 ? mss_ - (4 + 8 * blocks) : 64;
#endif
  return mss_;
}

#if VTR_TCP_SACK
unsigned connection::sack_blocks() const noexcept {
  if (!sack_on_)
    return 0;
  const unsigned want = range_count_ + (dsack_.begin != dsack_.end ? 1u : 0u);
  return std::min(want, max_sack_blocks - (timestamps_on() ? 1u : 0u));
}

// RFC 2883 4: the first duplicate since the last ACK is the one reported.
void connection::note_duplicate(seq begin, seq end) noexcept {
  if (sack_on_ && begin < end && dsack_.begin == dsack_.end)
    dsack_ = {begin, end};
}

// A dropped segment whose data all lies below RCV.NXT: received before (4.1.1).
void connection::note_old_duplicate(const segment& s) noexcept {
  const seq end = s.sequence + static_cast<std::uint32_t>(s.payload.size());
  if (!s.payload.empty() && end <= rcv_nxt_)
    note_duplicate(s.sequence, end);
}

void connection::fill_sack(segment& s) noexcept {
  // RFC 2018 4: the first block holds the latest out-of-order segment, the others the
  // ranges updated most recently before it; four fit, three beside timestamps. A D-SACK
  // (RFC 2883 4) goes ahead of them, followed by the range that holds it if one does
  // (4.1.2), which then is not repeated.
  const unsigned blocks = sack_blocks();
  unsigned b = 0;
  unsigned holder = range_count_; // none
  if (dsack_.begin != dsack_.end && b < blocks) {
    s.sack[b++] = {dsack_.begin, dsack_.end};
    for (unsigned i = 0; i < range_count_; ++i)
      if (ranges_[i].begin <= dsack_.begin && dsack_.end <= ranges_[i].end)
        holder = i;
    if (holder < range_count_ && b < blocks)
      s.sack[b++] = {ranges_[holder].begin, ranges_[holder].end};
  }
  dsack_ = {};
  for (unsigned i = range_count_; i-- > 0 && b < blocks;)
    if (i != holder)
      s.sack[b++] = {ranges_[i].begin, ranges_[i].end};
  s.sack_count = static_cast<std::uint8_t>(b);
}

void connection::sack_update(const segment& s) noexcept {
  // What this ACK (or SND.UNA) passed is no longer on the scoreboard.
  const seq una = s.acknowledgment > snd_una_ ? s.acknowledgment : snd_una_;
  unsigned n = 0;
  for (unsigned i = 0; i < sacked_count_; ++i) {
    sacked_range r = sacked_[i];
    if (r.end <= una)
      continue;
    if (r.begin < una)
      r.begin = una;
    sacked_[n++] = r;
  }
  sacked_count_ = n;
  for (unsigned b = 0; b < s.sack_count; ++b) {
    sacked_range r{s.sack[b].begin, s.sack[b].end};
    // Only blocks within what is outstanding (a D-SACK below the ACK, RFC 2883, or a
    // forged block beyond SND.MAX, says nothing about holes).
    if (!(r.begin < r.end) || r.end <= una || r.end > snd_max_)
      continue;
    if (r.begin < una)
      r.begin = una;
    // Merge with what it touches, then insert in order.
    for (unsigned i = 0; i < sacked_count_;) {
      if (r.begin <= sacked_[i].end && sacked_[i].begin <= r.end) {
        r.begin = std::min(r.begin, sacked_[i].begin);
        r.end = std::max(r.end, sacked_[i].end);
        for (unsigned j = i; j + 1 < sacked_count_; ++j)
          sacked_[j] = sacked_[j + 1];
        --sacked_count_;
        continue;
      }
      ++i;
    }
    unsigned at = 0;
    while (at < sacked_count_ && sacked_[at].begin < r.begin)
      ++at;
    if (sacked_count_ == max_sacked) {
      if (at == max_sacked)
        continue;      // above all four kept: the lowest holes matter first
      --sacked_count_; // the highest range goes
    }
    for (unsigned j = sacked_count_; j > at; --j)
      sacked_[j] = sacked_[j - 1];
    sacked_[at] = r;
    ++sacked_count_;
  }
}

std::uint32_t connection::sacked_above(seq x) const noexcept {
  std::uint32_t n = 0;
  for (unsigned i = 0; i < sacked_count_; ++i)
    if (sacked_[i].end > x)
      n += static_cast<std::uint32_t>(sacked_[i].end - std::max(sacked_[i].begin, x));
  return n;
}

std::pair<seq, std::uint32_t> connection::next_hole(seq rxt_mark,
                                                    time::instant now) const noexcept {
  const seq end = data_end();
  // Holes are the gaps between SND.UNA and the scoreboard's ranges, up to the highest
  // SACKed byte; RACK also looks above it, up to SND.MAX.
  seq limit = sacked_count_ ? sacked_[sacked_count_ - 1].end : snd_una_;
#if VTR_TCP_RACK
  if (rack_on())
    limit = snd_max_;
#endif
  if (end < limit)
    limit = end;
  // Where `lost` can change inside a hole: the mark, and with RACK the end of each logged
  // transmission. The first byte of each piece stands for the piece (one not logged
  // stands for what follows it up to the next end: never lost by RACK, conservatively).
  auto next_edge = [&](seq x, seq stop) {
    seq e = stop;
    if (x < rxt_mark && rxt_mark < e)
      e = rxt_mark;
#if VTR_TCP_RACK
    for (unsigned i = 0; i < xmit_count_; ++i)
      if (x < xmit_[i].end && xmit_[i].end < e)
        e = xmit_[i].end;
#endif
    return e;
  };
  auto lost = [&](seq x) {
#if VTR_TCP_RACK
    if (rack_on() && rack_lost(x, now))
      return true;
#else
    (void)now;
#endif
    return !(x < rxt_mark) && sack_lost(x);
  };
  seq x = snd_una_;
  unsigned i = 0;
  while (x < limit) {
    // Skip what is SACKed.
    while (i < sacked_count_ && !(x < sacked_[i].end))
      ++i;
    if (i < sacked_count_ && !(x < sacked_[i].begin)) {
      x = sacked_[i].end;
      continue;
    }
    const seq stop = i < sacked_count_ && sacked_[i].begin < limit ? sacked_[i].begin : limit;
    const seq e = next_edge(x, stop);
    if (lost(x))
      return {x, std::min(static_cast<std::uint32_t>(e - x), payload_max())};
    x = e;
  }
  return {x, 0};
}
#endif

void connection::enter_recovery() noexcept {
  // Limited transmit's segments are not counted (RFC 5681 3.2 step 2).
  cc_.on_triple_dup_ack(dup_acks_ > 0 ? flight_at_dup_ : flight(), mss_);
  in_recovery_ = true;
  recover_ = snd_max_;
  retransmit_one_ = true;
#if VTR_TCP_SACK
  rxt_next_ = snd_una_;
#endif
#if VTR_TCP_RACK
  // No probes in recovery (RFC 8985 7.2); a probe's episode ends in it, the window being
  // cut here already.
  tlp_deadline_ = time::instant::max();
  tlp_out_ = tlp_now_ = false;
#endif
  ++stats_.fast_retransmits;
}

#if VTR_TCP_RACK
void connection::xmit_note(seq begin, seq end, time::instant at, bool retx) noexcept {
  if (!(begin < end))
    return;
  // A byte's latest transmission is the one that counts: older records give way. A record
  // the new one splits keeps its lower part (the rest is forgotten, left to IsLost and
  // the RTO: never called lost on old information). New data starts at or past every
  // record's end and needs no scan.
  const bool beyond = xmit_count_ == 0 || !(begin < xmit_high_);
  for (unsigned i = 0; !beyond && i < xmit_count_;) {
    xmit_record& r = xmit_[i];
    if (!(begin < r.end) || !(r.begin < end)) {
      ++i; // apart
    } else if (r.begin < begin) {
      r.end = begin; // starts below: its lower part stays
      ++i;
    } else if (end < r.end) {
      r.begin = end; // ends above: its upper part stays
      ++i;
    } else { // inside: gone (trimmed, it would wrap round the sequence space)
      std::copy(xmit_ + i + 1, xmit_ + xmit_count_, xmit_ + i);
      --xmit_count_;
    }
  }
  if (xmit_count_ == max_xmit) {
    // Full: merge the two neighbours (in time and sequence) sent closest together, taking
    // the later time (which only delays a loss verdict); if none adjoin, the oldest goes.
    unsigned best = max_xmit;
    for (unsigned i = 0; i + 1 < xmit_count_; ++i)
      if (xmit_[i].end == xmit_[i + 1].begin && xmit_[i].retx == xmit_[i + 1].retx &&
          (best == max_xmit || xmit_[i + 1].at - xmit_[i].at < xmit_[best + 1].at - xmit_[best].at))
        best = i;
    if (best == max_xmit) {
      best = 0;
    } else {
      xmit_[best].end = xmit_[best + 1].end;
      xmit_[best].at = std::max(xmit_[best].at, xmit_[best + 1].at);
      ++best;
    }
    std::copy(xmit_ + best + 1, xmit_ + xmit_count_, xmit_ + best);
    --xmit_count_;
  }
  if (xmit_count_ == 0 || xmit_high_ < end)
    xmit_high_ = end;
  xmit_[xmit_count_++] = {begin, end, at, retx};
}

void connection::rack_on_ack(const segment& s, seq old_una, time::instant now) noexcept {
  const seq a = s.acknowledgment;
  const seq fack_before = rack_fack_;
  const seq una = old_una < a ? a : old_una; // everything below is delivered
  // One pass: what each record still has out goes to `out`. A record may be delivered in
  // part: a burst the device cut into segments (all sent at the record's time) of which
  // some were SACKed. Its delivered pieces count as transmissions at that time ending
  // where they end (RFC 8985 orders those by end sequence), and what is left of it stays
  // out as records of the same time, so a hole inside a burst is "sent before" the
  // segments SACKed above it. (A record cut into more pieces than the log holds loses
  // its highest ones: left to IsLost and the RTO, never called lost on old information.)
  xmit_record out[max_xmit];
  unsigned kept = 0;
  for (unsigned i = 0; i < xmit_count_; ++i) {
    const xmit_record r = xmit_[i];
    const bool stale = !(old_una < r.end); // acknowledged before (not kept, normally)
    // The highest byte of the record this ACK delivers (r.begin: none), cumulatively or
    // in a SACK block, and what is left of it.
    seq hi = r.begin;
    if (!stale && old_una < a && r.begin < a)
      hi = a < r.end ? a : r.end;
    seq cur = r.begin < una ? una : r.begin;
    while (!stale && cur < r.end) {
      // A block holding `cur` delivers up to its end; else the remainder runs up to the
      // lowest block above `cur` (or the record's end).
      seq next = r.end;
      bool inside = false;
      for (unsigned b = 0; b < s.sack_count; ++b) {
        const auto& blk = s.sack[b];
        if (!(blk.begin < blk.end))
          continue;
        if (!(cur < blk.begin) && cur < blk.end) {
          inside = true;
          next = blk.end < r.end ? blk.end : r.end;
          break;
        }
        if (cur < blk.begin && blk.begin < next)
          next = blk.begin;
      }
      if (inside) {
        if (hi < next)
          hi = next;
      } else if (kept < max_xmit) {
        out[kept++] = {cur, next, r.at, r.retx};
      }
      cur = next;
    }
    if (stale || !(r.begin < hi))
      continue;
    {
      const time::duration rtt = now - r.at;
      // RFC 8985 6.2 step 2: an ACK for a retransmission that came sooner than the least
      // RTT may be for the original; it says nothing about when the retransmission left.
      const bool ambiguous =
          r.retx && (rack_min_rtt_ == time::duration::max() || rtt < rack_min_rtt_);
      if (!ambiguous) {
        if (rtt < rack_min_rtt_) // (a retransmission's, unambiguous, is never below it)
          rack_min_rtt_ = rtt;
        // Step 2: the most recently sent delivered transmission (by time, then sequence).
        if (r.at > rack_xmit_ts_ || (r.at == rack_xmit_ts_ && rack_end_seq_ < hi)) {
          rack_xmit_ts_ = r.at;
          rack_end_seq_ = hi;
          rack_rtt_ = rtt;
        }
      }
      // Step 3: delivered below what an earlier ACK delivered, never resent: reordering.
      if (!r.retx && hi < fack_before)
        rack_reordering_ = true;
      if (rack_fack_ < hi)
        rack_fack_ = hi;
    }
  }
  std::copy(out, out + kept, xmit_);
  xmit_count_ = kept;
}

time::duration connection::rack_reo_wnd() const noexcept {
  // RFC 8985 6.2 step 4: no reordering window in recovery until reordering has been seen;
  // else a quarter of the least RTT, at most SRTT. (Its other case, DupThresh segments
  // SACKed, is IsLost at SND.UNA, which has started recovery by then. No adaptive
  // multiplier: the window does not grow with D-SACKs.)
  if (!rack_reordering_ && in_recovery_)
    return {};
  // (RFC 8985 caps it at SRTT, which a quarter of the least RTT never exceeds.)
  const time::duration base = rack_min_rtt_ == time::duration::max() ? srtt_ : rack_min_rtt_;
  return base / 4;
}

bool connection::rack_lost(seq x, time::instant now) const noexcept {
  if (rack_xmit_ts_ == time::instant::min())
    return false;
  for (unsigned i = 0; i < xmit_count_; ++i) {
    const xmit_record& r = xmit_[i];
    if (x < r.begin || !(x < r.end))
      continue;
    // Step 5: sent before the latest delivered transmission, and outstanding for longer
    // than its RTT and the reordering window.
    const bool before = r.at < rack_xmit_ts_ || (r.at == rack_xmit_ts_ && r.end < rack_end_seq_);
    return before && !(now < r.at + rack_rtt_ + rack_reo_wnd());
  }
  return false;
}

void connection::rack_arm(time::instant now) noexcept {
  // The reordering timer (RFC 8985 6.2 step 5): when the first transmission sent before
  // RACK's would be lost. Those already lost are left to the ACK clock (a timer due now
  // would fire again at once).
  rack_deadline_ = time::instant::max();
  if (rack_xmit_ts_ == time::instant::min())
    return;
  const time::duration wait = rack_rtt_ + rack_reo_wnd();
  for (unsigned i = 0; i < xmit_count_; ++i) {
    const xmit_record& r = xmit_[i];
    const bool before = r.at < rack_xmit_ts_ || (r.at == rack_xmit_ts_ && r.end < rack_end_seq_);
    const time::instant due = r.at + wait;
    if (before && now < due && due < rack_deadline_)
      rack_deadline_ = due;
  }
}

void connection::tlp_arm(time::instant now) noexcept {
  // RFC 8985 7.2: with data outstanding, out of recovery, no probe outstanding: two SRTTs
  // (one second before a sample), plus the worst delayed ACK when one segment is out, at
  // most until the RTO would expire (the probe then goes in its place, 7.3).
  // Loss recovery, fast or after a timeout, runs until SND.UNA passes `recover`; a FIN
  // alone outstanding is the RTO's; nothing in flight (or a closed window, which the
  // persist timer owns) stops the RTO and needs no probe.
  tlp_deadline_ = time::instant::max();
  if (!rack_on() || snd_una_ < recover_ || tlp_out_ || !(snd_una_ < data_end()) ||
      rto_deadline_ == time::instant::max())
    return;
  time::duration pto = have_rtt_ ? srtt_ * 2 : time::seconds(1);
  if (flight() <= mss_)
    pto += time::milliseconds(200);
  tlp_deadline_ = std::min(now + pto, rto_deadline_);
}
#endif

void connection::process_data(const segment& s, time::instant now) noexcept {
  if (state_ != state::established && state_ != state::fin_wait_1 && state_ != state::fin_wait_2)
    return;
  note_urgent(s);
  std::span<const std::byte> p = s.payload;
  seq sq = s.sequence;
  const seq fin_seq = s.sequence + static_cast<std::uint32_t>(s.payload.size());
  if (!p.empty()) {
    // Immediate ACK for anything not simply the next in-order data (RFC 5681 4.2: out of
    // order, duplicate, or filling a hole).
    const bool in_order = sq == rcv_nxt_ && range_count_ == 0;
    // "Full-sized" is the peer's sending MSS, which is not ours (`mss_`): it is estimated
    // as the largest segment received, up to the MSS we advertised, from 536 bytes.
    rcv_mss_ =
        std::max(rcv_mss_, static_cast<std::uint16_t>(std::min<std::size_t>(p.size(), cfg_.mss)));
    on_data_received(p.size() >= rcv_mss_, !in_order, now);
#if VTR_TCP_SACK
    // D-SACK (RFC 2883 4.1): the part received before, below RCV.NXT or in a range held.
    {
      const seq end = sq + static_cast<std::uint32_t>(p.size());
      if (sq < rcv_nxt_)
        note_duplicate(sq, std::min(end, rcv_nxt_));
      for (unsigned i = 0; i < range_count_; ++i)
        note_duplicate(std::max(sq, ranges_[i].begin), std::min(end, ranges_[i].end));
    }
#endif
    if (sq < rcv_nxt_) {
      const auto skip = static_cast<std::uint32_t>(rcv_nxt_ - sq);
      p = skip >= p.size() ? std::span<const std::byte>{} : p.subspan(skip);
      sq = rcv_nxt_;
    }
    const auto off = static_cast<std::uint32_t>(sq - rcv_nxt_);
    const std::size_t room = rx_.free();
    if (!p.empty() && off < room) {
      p = p.first(std::min<std::size_t>(p.size(), room - off));
      if (off == 0) {
        if (rx_.size() == 0 && range_count_ == 0 && !sink_.empty()) {
          const std::size_t n = std::min(p.size(), sink_.size());
          std::memcpy(sink_.data(), p.data(), n);
          sink_ = sink_.subspan(n);
          sunk_ += n;
          stats_.direct_bytes += n;
          rcv_nxt_ += static_cast<std::uint32_t>(n);
          p = p.subspan(n);
        }
        rcv_nxt_ += static_cast<std::uint32_t>(rx_.push(p));
      } else {
        ++stats_.out_of_order;
        rx_.write_at(rx_.size() + off, p);
        track_range({sq, sq + static_cast<std::uint32_t>(p.size())});
      }
      // Pull in buffered out-of-order ranges that are now contiguous.
      for (bool progress = true; progress;) {
        progress = false;
        for (unsigned i = 0; i < range_count_; ++i) {
          if (ranges_[i].begin <= rcv_nxt_) {
            if (ranges_[i].end > rcv_nxt_) {
              const auto extra = static_cast<std::uint32_t>(ranges_[i].end - rcv_nxt_);
              rx_.grow(extra);
              rcv_nxt_ += extra;
            }
            erase_range(i);
            progress = true;
            break;
          }
        }
      }
    }
  }
  if (s.has(flag::fin)) {
    ack_now_ = true;
    if (fin_seq == rcv_nxt_) {
      rcv_nxt_ += 1;
      fin_received_ = true;
    } else if (fin_seq > rcv_nxt_) {
      ooo_fin_ = true;
      ooo_fin_seq_ = fin_seq;
    }
  }
  if (ooo_fin_ && !fin_received_ && ooo_fin_seq_ == rcv_nxt_) {
    rcv_nxt_ += 1;
    fin_received_ = true;
    ooo_fin_ = false;
  }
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

void connection::on_timer(time::instant now) noexcept {
  if (now >= time_wait_deadline_) {
    enter_closed(std::nullopt);
    return;
  }
  if (now >= delack_deadline_) {
    delack_deadline_ = time::instant::max();
    ack_now_ = true;
  }
#if VTR_TCP_PACING
  if (now >= pace_deadline_) // the held data may go now (next_output)
    pace_deadline_ = time::instant::max();
#endif
  if (now >= keepalive_deadline_) {
    if (keepalive_sent_ >= cfg_.keepalive_probes) {
      rst_now_ = true;
      enter_closed(io::error::timed_out);
      return;
    }
    if (flight() == 0) { // only probe an idle connection
      keepalive_now_ = true;
      ++keepalive_sent_;
    }
    keepalive_deadline_ = now + cfg_.keepalive_interval;
  }
#if VTR_TCP_RACK
  if (now >= tlp_deadline_) {
    // The probe timeout (RFC 8985 7.3), before the RTO it may share an expiry with: one
    // segment goes to draw an ACK (with SACK blocks that RACK can act on), and the RTO
    // restarts behind it. (tlp_arm's conditions hold: only an ACK changes them, and it
    // arms the timer again.)
    tlp_deadline_ = time::instant::max();
    tlp_now_ = true;
    rto_deadline_ = now + rto_;
  }
#endif
  if (now >= rto_deadline_) {
    if (flight() == 0) {
      rto_deadline_ = time::instant::max();
    } else {
      ++retries_;
      const bool syn_state = state_ == state::syn_sent || state_ == state::syn_received;
      syn_timed_out_ |= syn_state;
      if (retries_ > (syn_state ? cfg_.max_syn_retransmissions : cfg_.max_retransmissions)) {
        if (!syn_state)
          rst_now_ = true;
        enter_closed(soft_error_.value_or(io::error::timed_out));
        return;
      }
      ++stats_.timeouts;
      // A path that drops full-sized segments without the ICMP that would say so (RFC 2923
      // 2.1): after repeated timeouts with such segments outstanding, send small ones.
      constexpr std::uint16_t min_mss = 536;
      if (!syn_state && cfg_.black_hole_timeouts > 0 && retries_ >= cfg_.black_hole_timeouts &&
          mss_ > min_mss && flight() > min_mss) {
        mss_path_ = min_mss;
        const std::uint16_t was = mss_;
        update_mss();
        cc_.on_mss_decrease(was, mss_);
        mss_reduced_ = true;
        ++stats_.mss_decreases;
        ++stats_.black_holes;
      }
      cc_.on_timeout(flight(), mss_);
#if VTR_TCP_ECN
      ecn_note_cut();
#endif
#if VTR_TCP_SACK
      // RFC 2018 8: the receiver may have discarded what it SACKed (reneged); after a
      // timeout the scoreboard is cleared and everything from SND.UNA goes again.
      if (sacked_count_ > 0)
        ++stats_.sack_cleared;
      sacked_count_ = 0;
      rxt_next_ = snd_una_;
#endif
#if VTR_TCP_RACK
      // Everything from SND.UNA goes again (go-back-N), each send replacing its record;
      // RACK starts no recovery before `recover`.
      rack_deadline_ = tlp_deadline_ = time::instant::max();
      tlp_out_ = tlp_now_ = false;
#endif
      in_recovery_ = false;
      recover_ = snd_max_; // RFC 6582 3.2 step 4
      dup_acks_ = 0;
      snd_nxt_ = snd_una_;
      rtt_active_ = false; // Karn
      rto_ = std::min(time::duration{rto_.ns * 2}, cfg_.rto_max);
      stats_.rto = rto_;
      rto_deadline_ = now + rto_;
    }
  }
#if VTR_TCP_RACK
  if (now >= rack_deadline_) {
    // The reordering timer (RFC 8985 6.3): what it waited for is now lost.
    rack_deadline_ = time::instant::max();
    if (rack_on() && flight() > 0) {
      const auto [at, n] = next_hole(in_recovery_ ? rxt_next_ : snd_una_, now);
      if (n > 0 && !in_recovery_ && !(snd_una_ < recover_)) {
        enter_recovery();
        if (rack_lost(at, now))
          ++stats_.rack_recoveries;
      } else if (n > 0 && in_recovery_) {
        retransmit_one_ = true;
      }
      rack_arm(now);
    }
  }
#endif
  if (now >= persist_deadline_) {
    // RFC 1122 4.2.2.17 keeps the window open only while the receiver answers the probes.
    // A peer that stops answering is gone: after as many unanswered probes as
    // retransmissions (R2), the connection is reset, as Linux does (tcp_retries2).
    if (probes_unanswered_ >= cfg_.max_retransmissions) {
      ++stats_.timeouts;
      rst_now_ = true;
      enter_closed(io::error::timed_out);
      return;
    }
    ++probes_unanswered_;
    probe_now_ = true;
    // An unanswered FIN probe goes again from SND.UNA (a data probe re-sends from there
    // by itself).
    if (snd_wnd_ == 0 && fin_sent_ && snd_una_ == data_end() && snd_nxt_ > snd_una_)
      snd_nxt_ = snd_una_;
    ++persist_backoff_;
    const unsigned shift = std::min(persist_backoff_, 7u);
    persist_deadline_ =
        now + std::min(time::duration{cfg_.persist_min.ns << shift}, time::seconds(60));
  }
}

time::instant connection::next_deadline() const noexcept {
  return std::min({rto_deadline_, persist_deadline_, time_wait_deadline_, delack_deadline_,
                   keepalive_deadline_
#if VTR_TCP_PACING
                   ,
                   pace_deadline_
#endif
#if VTR_TCP_RACK
                   ,
                   rack_deadline_, tlp_deadline_
#endif
  });
}

outgoing connection::make(std::uint8_t flags, seq s) noexcept {
  outgoing o;
  o.seg.flags = flags;
  o.seg.sequence = s;
  if (flags & flag::ack) {
    o.seg.acknowledgment = rcv_nxt_;
    delack_deadline_ = time::instant::max();
    unacked_segments_ = 0;
  }
#if VTR_TCP_TIMESTAMPS
  // Every segment once negotiated, and our SYN when offered (RFC 7323 3.2); a SYN
  // without ACK echoes 0, every other segment TS.Recent.
  if (ts_on_ || ((flags & flag::syn) && ts_offered_)) {
    o.seg.has_ts = true;
    o.seg.tsval = ts_clock(ts_now_);
    o.seg.tsecr = (flags & flag::ack) ? ts_recent_ : 0;
  }
  if (flags & flag::ack)
    last_ack_sent_ = rcv_nxt_;
#endif
#if VTR_TCP_SACK
  // Every ACK while out-of-order data is held (RFC 2018 4: SHOULD on every ACK that does
  // not acknowledge the highest sequence number received).
  if (sack_on_ && (flags & flag::ack) && !(flags & (flag::syn | flag::rst)))
    fill_sack(o.seg);
#endif
#if VTR_TCP_ECN
  if (ece_pending_ && (flags & flag::ack) && !(flags & (flag::syn | flag::rst)))
    o.seg.flags |= flag::ece;
#endif
  if (flags & flag::syn) { // the window in a SYN is never scaled (RFC 7323 2.2)
    o.seg.window = static_cast<std::uint16_t>(std::min<std::size_t>(rx_.free(), 65535));
    rcv_wnd_advertised_ = o.seg.window;
  } else {
    o.seg.window = window_field();
    rcv_wnd_advertised_ = std::uint32_t{o.seg.window} << rcv_shift_;
  }
  ack_now_ = false;
  ++stats_.segments_out;
  return o;
}

std::optional<outgoing> connection::next_output(time::instant now, std::uint32_t burst) noexcept {
#if VTR_TCP_TIMESTAMPS
  ts_now_ = now;
#endif
  if (rst_now_) {
    rst_now_ = false;
    return make(flag::rst | flag::ack, snd_max_); // SND.NXT: see the pure ACK below
  }
  if (rst_bare_) {
    rst_bare_ = false;
    const bool ack = ack_now_; // a pending ACK still goes, after the reset
    auto o = make(flag::rst, rst_seq_);
    ack_now_ = ack;
    return o;
  }
  switch (state_) {
  case state::closed:
    return std::nullopt;
  case state::syn_sent:
  case state::syn_received:
    if (snd_nxt_ == iss_) {
      if (snd_max_ != iss_)
        ++stats_.retransmissions;
      auto o = make(state_ == state::syn_sent ? flag::syn
                                              : static_cast<std::uint8_t>(flag::syn | flag::ack),
                    iss_);
      o.seg.mss = cfg_.mss;
      if (ws_offered_)
        o.seg.wscale = static_cast<std::int8_t>(wanted_shift());
#if VTR_TCP_SACK
      o.seg.sack_permitted = sack_offered_;
#endif
#if VTR_TCP_ECN
      // An ECN-setup SYN (ECE and CWR), unless one already timed out: a path that drops
      // such SYNs gets a plain one (RFC 3168 6.1.1.1). An ECN-setup SYN-ACK: ECE alone.
      if (state_ == state::syn_sent) {
        if (retries_ > 0)
          ecn_offered_ = false;
        if (ecn_offered_)
          o.seg.flags |= flag::ece | flag::cwr;
      } else if (ecn_on_) {
        o.seg.flags |= flag::ece;
      }
#endif
      snd_nxt_ = iss_ + 1;
      if (snd_max_ < snd_nxt_)
        snd_max_ = snd_nxt_;
      if (!rtt_active_ && retries_ == 0) {
        rtt_active_ = true;
        rtt_seq_ = iss_;
        rtt_start_ = now;
      }
      arm_rto(now);
      return o;
    }
    if (ack_now_ && state_ == state::syn_received)
      return make(flag::ack, snd_nxt_);
    ack_now_ = false;
    return std::nullopt;
  default:
    break;
  }

  const bool sending_state = state_ == state::established || state_ == state::close_wait ||
                             state_ == state::fin_wait_1 || state_ == state::closing ||
                             state_ == state::last_ack;
  if (sending_state) {
    const seq end = data_end();
    if (retransmit_one_) {
      retransmit_one_ = false;
#if VTR_TCP_SACK
      if (sack_on_ && in_recovery_ && snd_una_ < end) {
        // The next lost hole (RFC 6675 NextSeg rule 1); without one, SND.UNA if this
        // recovery has not resent it yet (NewReno's rule, for the first loss and after a
        // partial ACK); otherwise nothing: the segment goes as new data, if any.
        auto [at, n] = next_hole(rxt_next_, now);
        if (n == 0 && !(snd_una_ < rxt_next_)) {
          at = snd_una_;
          n = std::min(static_cast<std::uint32_t>(end - snd_una_), payload_max());
        }
        if (n > 0) {
          auto o = make(flag::ack | flag::psh, at);
          o.payload_offset = static_cast<std::size_t>(at - data_seq_);
          o.payload_length = n;
#if VTR_TCP_RACK
          if (rack_on()) {
            if (at < rxt_next_) // below the mark: resent already in this recovery
              ++stats_.rack_lost_retransmissions;
            xmit_note(at, at + n, now, true);
          }
#endif
          // A hole below the mark (RACK: its retransmission was lost) leaves the mark.
          if (rxt_next_ < at + n)
            rxt_next_ = at + n;
          ++stats_.retransmissions;
          if (at != snd_una_)
            ++stats_.sack_retransmissions;
          return o;
        }
      } else
#endif
          if (snd_una_ < end) {
        const auto n =
            std::min<std::uint32_t>(static_cast<std::uint32_t>(end - snd_una_), payload_max());
        auto o = make(flag::ack | flag::psh, snd_una_);
        o.payload_offset = static_cast<std::size_t>(snd_una_ - data_seq_);
        o.payload_length = n;
        ++stats_.retransmissions;
        return o;
      }
      if (fin_sent_ && snd_una_ == end) {
        ++stats_.retransmissions;
        return make(flag::fin | flag::ack, end);
      }
    }
    if (keepalive_now_) {
      keepalive_now_ = false;
      if (state_ == state::established || state_ == state::close_wait) {
        ++stats_.keepalive_probes;
        return make(flag::ack, snd_una_ - 1); // RFC 1122 4.2.3.6: SEG.SEQ = SND.NXT-1
      }
    }
    // A push is spent once SND.NXT has passed what was written before it, whatever moved
    // it there (checked on every send, so sequence wrap never revives a stale one).
    if (push_now_ && !(snd_nxt_ < push_end_))
      push_now_ = false;
#if VTR_TCP_RACK
    // A tail loss probe owed (RFC 8985 7.3): new data if the peer's window takes it, past
    // the congestion window; else the last segment again.
    bool tlp = tlp_now_;
    tlp_now_ = false;
#else
    constexpr bool tlp = false;
#endif
    if (snd_nxt_ < end) {
      // Restart after idle (RFC 5681 4.1): no new data for longer than an RTO.
      if (flight() == 0 && last_send_ != time::instant::max() && now - last_send_ > rto_)
        cc_.on_idle(cfg_.initial_window * mss_);
      // Limited transmit (RFC 3042, RFC 5681 3.2): the first two duplicate ACKs each let
      // one new segment out beyond cwnd, without changing it.
      const std::uint32_t limited =
          !in_recovery_ && dup_acks_ < 3 && snd_nxt_ == snd_max_ ? dup_acks_ * mss_ : 0;
      const std::uint32_t in_flight = static_cast<std::uint32_t>(snd_nxt_ - snd_una_);
      const bool probe = tlp;
      const std::uint32_t usable =
          std::min(snd_wnd_, std::max(cc_.window() + limited, probe ? in_flight + mss_ : 0u));
      const std::uint32_t can = usable > in_flight ? usable - in_flight : 0;
      const auto avail = static_cast<std::uint32_t>(end - snd_nxt_);
      const std::uint32_t full = payload_max();
      // With a burst, several full-sized segments go as one output (the device cuts it,
      // copying the header and its options to each); never one carrying URG or CWR, whose
      // flags belong on one segment only, nor a D-SACK, which reports a duplicate once
      // (RFC 2883 4): that output is one segment and the burst follows it.
      std::uint32_t most = full;
      bool one = snd_urgent_ && snd_up_ > snd_nxt_;
#if VTR_TCP_ECN
      one = one || (ecn_on_ && cwr_pending_);
#endif
#if VTR_TCP_SACK
      one = one || dsack_.begin != dsack_.end;
#endif
      if (burst > full && !one)
        most = burst;
      std::uint32_t n = std::min({avail, can, most});
      // Cut short by the burst or a window: whole segments now, the rest as a single
      // segment would go.
      if (n > full && n < avail)
        n = n / full * full;
      // Nagle and sender SWS avoidance (RFC 1122 4.2.3.4, RFC 9293 3.8.6.2.1): send a
      // full-sized segment; or, when nothing is outstanding (or Nagle is off, or the
      // application is closing), all remaining data or at least half the largest window
      // the peer has offered. Retransmissions (snd_nxt < snd_max) are never held.
      if (n > 0 && n < full && snd_nxt_ >= snd_max_) {
        const bool idle = snd_nxt_ == snd_una_;
        const bool push = cfg_.nodelay || fin_queued_ || push_now_ || idle;
        const bool enough = n == avail || (max_snd_wnd_ > 0 && n >= max_snd_wnd_ / 2);
        if (!(push && enough)) {
          ++stats_.nagle_holds;
          if (idle && can < std::min<std::uint32_t>(avail, full)) {
            // Held only by the peer's small window with nothing outstanding: the SWS
            // override timeout (RFC 9293 3.8.6.2.1), run on the persist timer, sends what
            // fits when it expires.
            if (probe_now_) {
              probe_now_ = false;
            } else {
              if (persist_deadline_ == time::instant::max())
                persist_deadline_ = now + std::max(rto_, cfg_.persist_min);
              n = 0;
            }
          } else {
            n = 0;
          }
        }
      }
      // Pacing: what goes from here (new data, and go-back-N after a timeout) waits for its
      // time; the fast and RACK retransmissions above do not. Before an RTT sample SRTT is
      // 0 and nothing is held; a tail loss probe comes at least 2 SRTT after the last send,
      // past any pacing time. The timer clears the deadline (on_timer) before the send.
#if VTR_TCP_PACING
      if (n > 0 && cfg_.pacing && now < pace_next_) {
        if (pace_deadline_ != pace_next_)
          ++stats_.pacing_holds;
        pace_deadline_ = pace_next_;
        n = 0;
      }
#endif
      if (n > 0) {
        const bool retransmission = snd_nxt_ < snd_max_;
#if VTR_TCP_PACING
        if (cfg_.pacing) {
          // The next new data goes when this has left at pct% of cwnd / SRTT (bytes over a
          // rate never above the window; the SRTT at most a minute: no overflow).
          const std::uint64_t pct =
              cc_.window() < cc_.ssthresh() ? cfg_.pacing_ss_percent : cfg_.pacing_ca_percent;
          const std::uint64_t srtt =
              static_cast<std::uint64_t>(std::min(srtt_, time::seconds(60)).ns);
          const std::uint64_t per = std::max<std::uint64_t>(cc_.window() * pct, 1);
          pace_next_ = std::max(pace_next_, now) +
                       time::duration{static_cast<std::int64_t>(n * srtt * 100 / per)};
        }
#endif
        // A queued FIN rides with the last byte when the peer's window has room for it too
        // (it takes one sequence number); otherwise it follows on its own. The congestion
        // window does not hold it back: a FIN on its own is not held either.
        const bool fin = fin_queued_ && n == avail && in_flight + n < snd_wnd_;
        auto o = make(static_cast<std::uint8_t>(flag::ack | (n == avail ? flag::psh : 0) |
                                                (fin ? flag::fin : 0)),
                      snd_nxt_);
        o.payload_offset = static_cast<std::size_t>(snd_nxt_ - data_seq_);
        o.payload_length = n;
        o.segment_size = n > full ? full : 0;
        if (snd_urgent_ && snd_up_ > snd_nxt_) {
          o.seg.flags |= flag::urg;
          o.seg.urgent = static_cast<std::uint16_t>(
              std::min<std::uint32_t>(static_cast<std::uint32_t>(snd_up_ - snd_nxt_), 65535));
        }
#if VTR_TCP_ECN
        // New data is ECN-capable, ECT(0); retransmissions, pure ACKs, window probes and
        // SYNs never are (RFC 3168 6.1.1, 6.1.4 to 6.1.6). The first new data after a
        // window cut carries CWR (6.1.2).
        if (ecn_on_ && !retransmission) {
          o.seg.ecn = ecn::ect0;
          if (cwr_pending_) {
            o.seg.flags |= flag::cwr;
            cwr_pending_ = false;
          }
        }
#endif
        if (retransmission)
          ++stats_.retransmissions;
        else if (!rtt_active_) {
          rtt_active_ = true;
          rtt_seq_ = snd_nxt_;
          rtt_start_ = now;
        }
        snd_nxt_ += n;
        if (fin) {
          fin_sent_ = true;
          snd_nxt_ = end + 1;
        }
        if (snd_max_ < snd_nxt_)
          snd_max_ = snd_nxt_;
        last_send_ = now;
        arm_rto(now);
#if VTR_TCP_RACK
        if (rack_on()) {
          xmit_note(o.seg.sequence, o.seg.sequence + n, now, retransmission);
          if (probe) {
            tlp_out_ = true;
            tlp_retx_ = false;
            tlp_end_ = snd_nxt_;
            ++stats_.tlp_probes;
          }
          tlp_arm(now);
        }
#endif
        return o;
      }
    }
#if VTR_TCP_RACK
    if (tlp) {
      // No new data could go: the last segment sent goes again.
      const seq sent_end = snd_max_ < end ? snd_max_ : end;
      if (snd_una_ < sent_end && snd_wnd_ > 0) {
        const std::uint32_t outstanding = static_cast<std::uint32_t>(sent_end - snd_una_);
        const std::uint32_t n = std::min(outstanding, payload_max());
        const seq at = sent_end - n;
        auto o = make(flag::ack | flag::psh, at);
        o.payload_offset = static_cast<std::size_t>(at - data_seq_);
        o.payload_length = n;
        xmit_note(at, sent_end, now, true);
        tlp_out_ = tlp_retx_ = true;
        tlp_end_ = sent_end;
        ++stats_.tlp_probes;
        ++stats_.retransmissions;
        return o;
      }
    }
#endif
    // Zero-window probe (RFC 9293 3.8.6.1): with the peer's window closed, each expiry of
    // the persist timer sends the first unacknowledged byte. The byte is ordinary sequence
    // space: SND.NXT moves past it, so a peer that accepts it can acknowledge it (with the
    // window open or still closed). A refused or lost probe is sent again from SND.UNA at
    // the next expiry. The persist timer, not the RTO, owns a closed window, so probes the
    // peer answers never time the connection out.
    if (snd_wnd_ == 0 && snd_una_ < end && snd_nxt_ - snd_una_ <= 1) {
      if (probe_now_) {
        probe_now_ = false;
        ++stats_.window_probes;
        auto o = make(flag::ack, snd_una_);
        o.payload_offset = static_cast<std::size_t>(snd_una_ - data_seq_);
        o.payload_length = 1;
        snd_nxt_ = snd_una_ + 1;
        if (snd_max_ < snd_nxt_)
          snd_max_ = snd_nxt_;
        last_send_ = now;
        return o;
      }
      if (persist_deadline_ == time::instant::max())
        persist_deadline_ = now + std::max(rto_, cfg_.persist_min);
    }
    if (fin_queued_ && snd_nxt_ == end) {
      // The FIN takes one sequence number. With no room for it in the peer's window it
      // would be outside the window (RFC 9293 3.10.7.4: unacceptable), and the RTO would
      // count the peer's refusals as losses: it waits for the persist timer instead and
      // goes as the window probe, which R2 bounds (probes_unanswered_).
      const bool room = static_cast<std::uint32_t>(end - snd_una_) < snd_wnd_;
      if (!room && !probe_now_) {
        if (persist_deadline_ == time::instant::max())
          persist_deadline_ = now + std::max(rto_, cfg_.persist_min);
      } else {
        if (!room) {
          probe_now_ = false;
          ++stats_.window_probes;
        } else if (fin_sent_) {
          ++stats_.retransmissions;
        }
        fin_sent_ = true;
        auto o = make(flag::fin | flag::ack, end);
        snd_nxt_ = end + 1;
        if (snd_max_ < snd_nxt_)
          snd_max_ = snd_nxt_;
        if (room)
          arm_rto(now);
        last_send_ = now;
        return o;
      }
    }
  }
  // A pure ACK carries the highest sequence number sent (RFC 9293's SND.NXT, which never
  // moves back), not snd_nxt_: after a timeout snd_nxt_ is rewound to resend from
  // SND.UNA, and an ACK numbered below the peer's RCV.NXT is unacceptable to it, so its
  // acknowledgment would be discarded. With both sides retransmitting, each dropped the
  // other's ACKs until both timed out.
  if (ack_now_)
    return make(flag::ack, snd_max_);
  return std::nullopt;
}

void connection::not_sent(const outgoing& o) noexcept {
  ++stats_.not_sent;
  const std::uint8_t f = o.seg.flags;
  ack_now_ = true; // whatever it acknowledged is still owed (make() cleared the obligation)
  if (f & flag::rst) {
    if (f & flag::ack)
      rst_now_ = true;
    else
      rst_bare_ = true; // rst_seq_ is unchanged
    return;
  }
  // Sequence space the segment consumed: SYN and FIN count one each (RFC 9293 3.4).
  const std::uint32_t len = static_cast<std::uint32_t>(o.payload_length) +
                            ((f & flag::syn) ? 1u : 0u) + ((f & flag::fin) ? 1u : 0u);
#if VTR_TCP_RACK
  // (Its transmission stays logged: it goes again, and that replaces the record.)
  if (tlp_out_ && o.payload_length > 0 &&
      tlp_end_ == o.seg.sequence + static_cast<std::uint32_t>(o.payload_length)) {
    tlp_out_ = false; // the probe never left: it is owed again
    tlp_now_ = true;
  }
#endif
  if (len == 0) {
    if (o.seg.sequence == snd_una_ - 1 && o.seg.sequence != snd_nxt_)
      keepalive_now_ = true; // RFC 1122 4.2.3.6 probe
    return;                  // a pure ACK: ack_now_ resends it
  }
  if (o.seg.sequence + len == snd_nxt_) {
    // The latest segment: SND.NXT goes back to its start. SND.MAX stays, so the resend
    // counts as a retransmission and the ACK checks still accept what was sent before.
    snd_nxt_ = o.seg.sequence;
    if (rtt_active_ && rtt_seq_ == o.seg.sequence)
      rtt_active_ = false; // it was never timed on the wire
    if (snd_wnd_ == 0 && (o.payload_length == 1 || (o.payload_length == 0 && (f & flag::fin))))
      probe_now_ = true; // a zero-window probe (a byte, or the FIN) goes again
  } else if (o.seg.sequence == snd_una_) {
    retransmit_one_ = true; // a retransmission from SND.UNA that did not move SND.NXT
#if VTR_TCP_SACK
    if (in_recovery_ && rxt_next_ == o.seg.sequence + len)
      rxt_next_ = o.seg.sequence;
  } else if (in_recovery_ && rxt_next_ == o.seg.sequence + len) {
    rxt_next_ = o.seg.sequence; // a hole retransmission: the hole goes again
    retransmit_one_ = true;
#endif
  }
}

void connection::copy_payload(const outgoing& o, std::span<std::byte> out) const noexcept {
  tx_.peek(o.payload_offset, out.first(o.payload_length));
}

std::size_t connection::read(std::span<std::byte> out) noexcept {
  const std::size_t n = rx_.peek(0, out);
  rx_.consume(n);
  rcv_read_ += static_cast<std::uint32_t>(n);
  if (rcv_urgent_ && rcv_read_ >= rcv_up_)
    rcv_urgent_ = false;
  if (n && (state_ == state::established || state_ == state::fin_wait_1 ||
            state_ == state::fin_wait_2)) {
    const std::uint32_t w = std::uint32_t{window_field()} << rcv_shift_;
    const std::uint32_t threshold =
        std::min<std::uint32_t>(mss_, static_cast<std::uint32_t>(rx_.capacity() / 2));
    if (w >= rcv_wnd_advertised_ + threshold)
      ack_now_ = true; // window update (receiver-side SWS avoidance, RFC 9293 3.8.6.2.2)
  }
  return n;
}

std::size_t connection::write(std::span<const std::byte> in) noexcept {
  if (!can_write())
    return 0;
  return tx_.push(in);
}

bool connection::write_external(std::span<const std::byte> in, std::uint16_t token) noexcept {
  return can_write() && tx_.push_external(in, token);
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
  orphaned_ = true;
  if (state_ == state::fin_wait_2 && time_wait_deadline_ == time::instant::max())
    time_wait_deadline_ = now + cfg_.orphan_fin_timeout;
}

void connection::abort() noexcept {
  const bool synchronized =
      state_ != state::closed && state_ != state::syn_sent && state_ != state::time_wait;
  enter_closed(io::error::connection_aborted);
  rst_now_ = synchronized;
  rx_.clear();
  tx_.clear();
  sink_ = {};
  sunk_ = 0;
}

} // namespace VTR_TCP_ABI
} // namespace vtr::tcp
