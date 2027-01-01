// The QUIC connection: building datagrams (coalesced packets, frames, padding,
// amplification and congestion limits), acknowledgements, loss detection and the probe
// timeout (RFC 9002), and key updates (RFC 9001 6).
#include <algorithm>
#include <vtr/quic/connection.hpp>
#include <vtr/quic/larger_datagrams.hpp>

namespace vtr::quic {

namespace {
constexpr std::size_t lvl(level l) noexcept { return static_cast<std::size_t>(l); }
constexpr std::uint64_t none = ~std::uint64_t{0};
// With less than this left of the anti-amplification limit nothing is sent.
constexpr std::size_t least_datagram = 64;
// How long credit for streams waits for a packet that the peer acknowledges anyway.
constexpr duration credit_rides_after = time::seconds(1);
} // namespace

struct connection::builder {
  writer w;
  detail::sent_packet rec{};
  bool eliciting = false;
  bool cwnd_ok = true;

  [[nodiscard]] bool full() const noexcept { return rec.nframes >= max_frames_per_packet; }
  // Of the frames that are sent again, NEW_CONNECTION_ID at most. It is a probing frame (RFC
  // 9000 9.1): a server does not follow a client to a new address for it, and acknowledges it
  // to the old one, so a client's probe has a PING beside it.
  [[nodiscard]] bool only_ids() const noexcept {
    for (std::size_t i = 0; i < rec.nframes; ++i)
      if (rec.frames[i].kind != detail::frame_kind::new_connection_id)
        return false;
    return true;
  }
  void note(detail::frame_kind k, std::uint64_t id = 0, std::uint64_t off = 0, std::size_t len = 0,
            bool fin = false) noexcept {
    auto& f = rec.frames[rec.nframes++];
    f.kind = k;
    f.id = id;
    f.offset = off;
    f.len = static_cast<std::uint16_t>(len);
    f.fin = fin;
    eliciting = true;
  }
  // Runs `write` on the writer; undoes it if it did not fit.
  template <class F>
  bool put(F&& write) noexcept {
    const std::size_t at = w.size();
    write(w);
    if (!w.ok()) {
      w.rollback(at);
      return false;
    }
    return true;
  }
};

// ---------------------------------------------------------------------------------------
// What to send

bool connection::can_send_level(level l) const noexcept {
  const auto& s = spaces_[lvl(l)];
  return !s.discarded && s.write->valid() && (l != level::application || complete_);
}

std::uint64_t connection::amp_budget(std::size_t p) const noexcept {
  if (role_ == role::client || paths_[p].validated)
    return none;
  const std::uint64_t allowed = paths_[p].received * 3;
  return allowed > paths_[p].sent ? allowed - paths_[p].sent : 0;
}

bool connection::stream_sendable(const detail::stream_slot& s) const noexcept {
  using detail::send_state;
  if (s.reset_pending || s.stop_pending || s.max_data_pending || s.blocked_pending)
    return true;
  if (s.tx_state != send_state::send && s.tx_state != send_state::data_sent)
    return false;
  if (s.tx.has_lost())
    return true;
  if (s.fin_pending && s.tx.next == s.fin_at)
    return true;
  const bool ready =
      s.fin || s.tx.end - s.tx.next >= cfg_.max_datagram_size - 64 || (s.flush && !tail_waits(s));
  const std::uint64_t credit = tx_max_data_ > tx_data_ ? tx_max_data_ - tx_data_ : 0;
  return ready && s.tx.end > s.tx.next && s.tx.next < s.tx_limit && credit > 0;
}

bool connection::send_ended(stream_id id) const noexcept {
  const auto* s = find_stream(id);
  if (!s)
    return true;
  using detail::send_state;
  const send_state st = s->tx_state;
  return st == send_state::data_sent || st == send_state::data_recvd ||
         st == send_state::reset_sent || st == send_state::reset_recvd;
}

bool connection::send_acknowledged(stream_id id) const noexcept {
  const auto* s = find_stream(id);
  if (!s)
    return true;
  using detail::send_state;
  return s->tx_state == send_state::data_recvd || s->tx_state == send_state::reset_recvd;
}

std::uint64_t connection::unacknowledged(stream_id id) const noexcept {
  const auto* s = find_stream(id);
  if (!s || s->tx_state == detail::send_state::reset_sent ||
      s->tx_state == detail::send_state::reset_recvd)
    return 0;
  return s->tx.end - s->tx.base;
}

bool connection::streams_acknowledged(stream_kind kind) const noexcept {
  using detail::send_state;
  for (const auto& s : mem_.streams)
    if (s.used && is_uni(s.id) == (kind == stream_kind::uni) &&
        s.tx_state != send_state::reset_sent && s.tx_state != send_state::reset_recvd &&
        (s.tx.end != s.tx.base || (s.fin && !s.fin_acked)))
      return false;
  return true;
}

bool connection::has_eliciting(level l) const noexcept {
  const auto& s = spaces_[lvl(l)];
  if (s.probe || s.ctx.has_lost() || s.ctx.next < s.ctx.end)
    return true;
  if (l != level::application)
    return false;
  if (handshake_done_pending_ || max_data_pending_ || data_blocked_pending_ ||
      max_streams_bidi_pending_ || max_streams_uni_pending_ || streams_blocked_bidi_pending_ ||
      streams_blocked_uni_pending_ || retire_owed())
    return true;
  for (const auto& c : local_cids_)
    if (c.live && c.announce)
      return true;
  for (const auto& st : mem_.streams)
    if (st.used && stream_sendable(st))
      return true;
  return shares_ && held_fills_packet();
}

// Every sent-packet record of the space is live: new ack-eliciting data waits for ACKs as
// it would for the congestion window (an evicted record is sent again, and sending it
// would evict the next one, without end). Probes still go, evicting the oldest.
bool connection::ring_full(const space& s) const noexcept {
  if (s.count < s.ring.size())
    return false;
  for (std::size_t i = 0; i < s.count; ++i)
    if (!s.ring[(s.head + i) % s.ring.size()].live)
      return false;
  return true;
}

bool connection::may_send_new(const space& s) const noexcept {
  return s.probe || (cc_.in_flight() < cc_.window() && !ring_full(s));
}

bool connection::wants(level l, std::size_t p, bool probe_path) const noexcept {
  const auto& s = spaces_[lvl(l)];
  const auto& pa = paths_[p];
  if (probe_path)
    return l == level::application && (pa.response_pending || pa.challenge_pending);
  if (!s.received.empty() && s.ack_pending)
    return true;
  if (l == level::application && (pa.response_pending || pa.challenge_pending))
    return true;
  return may_send_new(s) && has_eliciting(l);
}

connection::datagram connection::send(std::span<std::byte> out, instant now) noexcept {
  now_ = now;
  if (mem_.holder != nullptr && mem_.holder->untimed)
    (this->*pooled().time_rings)(now);
  datagram d{};
  if (state_ == conn_state::idle || state_ == conn_state::closed || state_ == conn_state::draining)
    return d;
  start_closing_period(now);
  if (state_ == conn_state::closing && !close_pending_)
    return d;
  std::size_t p = active_;
  bool probe = false;
  if (state_ != conn_state::closing && can_send_level(level::application)) {
    // Not while its anti-amplification limit is used up: what is owed there waits for the
    // peer's next datagram from there, and this path goes on.
    for (std::size_t i = 0; i < paths_.size() && !probe; ++i)
      if (i != active_ && paths_[i].live && paths_[i].peer_cid < peer_cids_.size() &&
          (paths_[i].response_pending || paths_[i].challenge_pending) &&
          amp_budget(i) >= least_datagram) {
        p = i;
        probe = true;
      }
  }
  std::array<level, level_count> ls{};
  std::size_t n = 0;
  for (std::size_t i = 0; i < level_count; ++i) {
    const auto l = static_cast<level>(i);
    if (state_ == conn_state::closing) {
      if (!spaces_[i].discarded && spaces_[i].write->valid())
        ls[n++] = l;
    } else if (can_send_level(l) && wants(l, p, probe)) {
      ls[n++] = l;
    }
  }
  if (n == 0)
    return d;
  std::size_t limit = std::min(out.size(), cfg_.max_datagram_size);
  const std::uint64_t budget = amp_budget(p);
  if (budget < limit)
    limit = static_cast<std::size_t>(budget);
  if (limit < least_datagram) {
    ++stats_.amplification_blocked;
    return d;
  }
  // 14.1: a client pads every datagram with an Initial; a server pads datagrams with an
  // ack-eliciting Initial; 8.2.1, 8.2.2: PATH_CHALLENGE and PATH_RESPONSE datagrams too
  // (within the amplification limit).
  bool pad = false;
  const auto& ini = spaces_[0];
  const bool has_initial = ls[0] == level::initial;
  if (has_initial && state_ != conn_state::closing)
    pad = role_ == role::client || ini.probe || ini.ctx.has_lost() || ini.ctx.next < ini.ctx.end;
  if (has_initial && state_ == conn_state::closing)
    pad = role_ == role::client;
  if (paths_[p].response_pending || paths_[p].challenge_pending)
    pad = true;
  std::size_t target = pad ? std::min(limit, min_initial_datagram) : 0;
  if (mem_.larger != nullptr && !probe)
    if (const std::size_t larger = mem_.larger->calls_.next(*this, out.size(), limit); larger != 0)
      limit = target = larger, d.asks = true; // a probe of the path, in a packet of its own
  std::size_t used = 0;
  for (std::size_t i = 0; i < n; ++i) {
    const std::size_t min_size = (i + 1 == n && target > used) ? target - used : 0;
    used += build_packet(ls[i], out.subspan(used, limit - used), p, min_size, probe, now);
  }
  if (mem_.larger != nullptr && !probe)
    mem_.larger->calls_.sent(*this, used);
  if (state_ == conn_state::closing)
    close_pending_ = false;
  if (used == 0)
    return d;
  paths_[p].sent += used;
  ++stats_.datagrams_sent;
  stats_.bytes_sent += used;
  if (discard_initial_after_) {
    discard_initial_after_ = false;
    discard(level::initial); // 4.9.1: a client's first Handshake packet ends Initial
  }
  if (state_ != conn_state::closing)
    set_loss_timer(now);
  d.size = used;
  d.to = paths_[p].addr;
  d.local = paths_[p].local;
  return d;
}

// ---------------------------------------------------------------------------------------
// Building one packet

std::size_t connection::build_packet(level l, std::span<std::byte> area, std::size_t p,
                                     std::size_t min_size, bool probe, instant now) noexcept {
  auto& s = spaces_[lvl(l)];
  if (l == level::application && state_ != conn_state::closing &&
      packets_in_phase_ >= confidentiality_limit()) {
    // RFC 9001 6.6: a new key before the limit, or stop.
    if (!update_keys()) {
      fail(transport_error::aead_limit_reached);
      return 0;
    }
  }
  const packet_key& key = *s.write;
  const bool long_header = l != level::application;
  const std::uint64_t pn = s.next_pn;
  const std::size_t pn_len = long_header ? 4 : packet_number_length(pn, s.largest_acked);
  const auto& dcid = peer_cids_[paths_[p].peer_cid].cid;
  writer h(area);
  std::byte* length_at = nullptr;
  if (long_header) {
    const std::uint8_t type = l == level::initial ? 0 : 2;
    h.u8(static_cast<std::uint8_t>(0xc0 | (type << 4) | (pn_len - 1)));
    h.uint(version_1, 4);
    h.u8(static_cast<std::uint8_t>(dcid.size()));
    h.bytes(dcid.bytes());
    h.u8(static_cast<std::uint8_t>(local_cids_[0].cid.size()));
    h.bytes(local_cids_[0].cid.bytes());
    if (l == level::initial) {
      const std::size_t tl = role_ == role::client ? retry_token_len_ : 0;
      h.varint(tl);
      h.bytes(std::span(retry_token_.data(), tl));
    }
    length_at = h.reserve(2);
  } else {
    h.u8(static_cast<std::uint8_t>(0x40 | (write_phase_ ? 0x04 : 0) | (pn_len - 1)));
    h.bytes(dcid.bytes());
  }
  const std::size_t pn_at = h.size();
  h.uint(pn, pn_len);
  if (!h.ok())
    return 0;
  const std::size_t hdr = h.size();
  if (area.size() < hdr + aead_tag_size + 8)
    return 0;
  builder b{writer(area.subspan(hdr, area.size() - hdr - aead_tag_size))};
  b.cwnd_ok = may_send_new(s);
  if (!b.cwnd_ok)
    cwnd_limited_ = true;
  add_frames(b, l, p, probe);
  std::size_t need = 0;
  const std::size_t payload = b.w.size();
  // Room for the header protection sample (RFC 9001 5.4.2), and the padding asked for.
  if (pn_len + payload < 4)
    need = 4 - pn_len - payload;
  if (min_size > hdr + payload + need + aead_tag_size)
    need = min_size - (hdr + payload + aead_tag_size);
  if (payload == 0 && min_size == 0)
    return 0;
  if (need) {
    need = std::min(need, b.w.remaining());
    b.w.zeros(need);
    b.rec.in_flight = true; // PADDING counts in flight (RFC 9002 2)
  }
  const std::size_t body = b.w.size();
  if (body == 0 || pn_len + body < 4)
    return 0;
  if (long_header)
    put_varint_at(length_at, pn_len + body + aead_tag_size, 2);
  if (!key.seal(pn, area.first(hdr), area.subspan(hdr, body),
                area.subspan(hdr, body + aead_tag_size)))
    return 0;
  const std::size_t total = hdr + body + aead_tag_size;
  (void)protect_header(key, area.first(total), pn_at, pn_len);
  auto& rec = b.rec;
  rec.pn = pn;
  rec.time = now;
  rec.size = static_cast<std::uint32_t>(total);
  rec.epoch = epoch_;
  rec.ack_eliciting = b.eliciting;
  rec.in_flight = rec.in_flight || b.eliciting;
  ++s.next_pn;
  s.largest_sent = pn;
  ++stats_.packets_sent;
  // A packet that probes the other path has no record: neither its loss nor its bytes say
  // anything of the active path, whose window and timer go on without it (9.4). Its frames
  // are not sent again; `challenge_next` is the timer of a PATH_CHALLENGE.
  if (!probe && (rec.in_flight || rec.ack_eliciting))
    record(l, rec, now);
  else if (!probe)
    note_ack_only(s, pn, now);
  if (b.eliciting) {
    if (!probe)
      s.probe = false;
    if (idle_restart_on_send_) {
      restart_idle(now);
      idle_restart_on_send_ = false;
    }
  }
  if (l == level::application) {
    ++packets_in_phase_;
    if (cfg_.key_update_interval && packets_in_phase_ >= cfg_.key_update_interval)
      (void)update_keys();
  }
  if (role_ == role::client && l == level::handshake && !sent_handshake_) {
    sent_handshake_ = true;
    discard_initial_after_ = true;
  }
  return total;
}

void connection::write_ack_frame(builder& b, level l, instant now) noexcept {
  auto& s = spaces_[lvl(l)];
  const auto rs = s.received.ranges();
  std::array<std::uint64_t, 2 * received_ranges> r{};
  std::size_t n = 0;
  for (std::size_t i = rs.size(); i-- > 0;) {
    r[2 * n] = rs[i].hi - 1;
    r[2 * n + 1] = rs[i].lo;
    ++n;
  }
  std::uint64_t delay = 0;
  if (l == level::application && now > s.largest_received_time) {
    const std::int64_t us = (now - s.largest_received_time).count_us();
    delay = static_cast<std::uint64_t>(us) >> cfg_.ack_delay_exponent;
  }
  // As many ranges as fit, the newest first.
  while (n > 0 && !b.put([&](writer& w) { write_ack(w, delay, std::span(r.data(), 2 * n)); }))
    --n;
  if (n == 0)
    return;
  s.ack_pending = false;
  s.unacked_eliciting = 0;
  s.ack_deadline = instant::max();
  b.rec.ack_largest = r[0];
  if (l == level::application && peer_update_unconfirmed_ && r[0] >= peer_update_pn_)
    peer_update_unconfirmed_ = false;
}

bool connection::add_crypto(builder& b, level l) noexcept {
  auto& c = spaces_[lvl(l)].ctx;
  bool any = false;
  while (!b.full()) {
    const std::size_t rem = b.w.remaining();
    const std::size_t overhead = 1 + varint_size(c.end) + varint_size(rem);
    if (rem <= overhead)
      break;
    std::uint64_t off = 0;
    std::size_t len = 0;
    bool resend = false;
    if (!c.next_range(c.end, rem - overhead, off, len, resend))
      break;
    const bool ok = b.put([&](writer& w) {
      w.u8(static_cast<std::uint8_t>(frame_type::crypto));
      w.varint(off);
      w.varint(len);
      if (std::byte* dst = w.reserve(len))
        c.copy_out(off, std::span(dst, len));
    });
    if (!ok)
      break;
    b.note(detail::frame_kind::crypto, 0, off, len);
    c.sent(off, len, resend);
    if (resend)
      stats_.retransmitted_bytes += len;
    any = true;
  }
  return any;
}

void connection::add_stream_frames(builder& b) noexcept {
  using detail::send_state;
  const std::size_t n = mem_.streams.size();
  const std::size_t threshold = cfg_.max_datagram_size - 64;
  // The packet of a second PTO in a row: a peer takes the first bytes that it misses, but may drop
  // any others for their gap, and then acknowledges nothing of the packet (buffer_ranges).
  const bool firsts = spaces_[lvl(level::application)].probe && pto_count_ > 1;
  for (std::size_t i = 0; i < n && !b.full(); ++i) {
    auto& s = mem_.streams[(rr_ + i) % n];
    if (!s.used)
      continue;
    // Stream control frames first.
    if (s.reset_pending && !b.full() &&
        b.put([&](writer& w) { write_reset_stream(w, s.id, s.reset_code, s.tx.next); })) {
      b.note(detail::frame_kind::reset_stream, s.id, s.tx.next);
      s.reset_pending = false;
    }
    if (s.stop_pending && !b.full() &&
        b.put([&](writer& w) { write_stop_sending(w, s.id, s.stop_code); })) {
      b.note(detail::frame_kind::stop_sending, s.id);
      s.stop_pending = false;
    }
    if (s.max_data_pending && !b.full() &&
        b.put([&](writer& w) { write_max_stream_data(w, s.id, s.rx_limit); })) {
      b.note(detail::frame_kind::max_stream_data, s.id);
      s.max_data_pending = false;
    }
    const auto say_blocked = [&] {
      if (s.blocked_pending && !b.full() &&
          b.put([&](writer& w) { write_stream_data_blocked(w, s.id, s.blocked_at); })) {
        b.note(detail::frame_kind::stream_data_blocked, s.id, s.blocked_at);
        s.blocked_pending = false;
      }
    };
    say_blocked();
    if (s.tx_state != send_state::send && s.tx_state != send_state::data_sent)
      continue;
    const bool ready = shares_ || s.flush || s.fin || s.tx.end - s.tx.next >= threshold;
    while (!b.full()) {
      const std::uint64_t credit = tx_max_data_ > tx_data_ ? tx_max_data_ - tx_data_ : 0;
      std::uint64_t limit = std::min(s.tx_limit, s.tx.next + credit);
      if (!ready)
        limit = s.tx.next; // hold new bytes until there is a packet's worth (decision 0063)
      const std::size_t rem = b.w.remaining();
      const std::size_t overhead = stream_header_size(s.id, s.tx.end, rem);
      if (rem <= overhead)
        break;
      std::uint64_t off = 0;
      std::size_t len = 0;
      bool resend = false;
      if (!s.tx.next_range(limit, rem - overhead, off, len, resend) || (firsts && off != s.tx.base))
        break;
      const bool fin = s.fin && s.fin_pending && off + len == s.fin_at;
      const bool ok = b.put([&](writer& w) {
        write_stream_header(w, s.id, off, len, fin);
        if (std::byte* dst = w.reserve(len))
          s.tx.copy_out(off, std::span(dst, len));
      });
      if (!ok)
        break;
      b.note(detail::frame_kind::stream, s.id, off, len, fin);
      s.tx.sent(off, len, resend);
      if (resend) {
        stats_.retransmitted_bytes += len;
      } else {
        tx_data_ += len;
        s.promised -= static_cast<std::uint32_t>(std::min<std::size_t>(s.promised, len));
      }
      if (fin)
        s.fin_pending = false;
    }
    // FIN on its own once every byte has gone (or was sent before the shutdown).
    if (s.fin_pending && s.tx.next == s.fin_at && !b.full() &&
        b.put([&](writer& w) { write_stream_header(w, s.id, s.fin_at, 0, true); })) {
      b.note(detail::frame_kind::stream, s.id, s.fin_at, 0, true);
      s.fin_pending = false;
    }
    // Blocked by flow control: say so once per limit (4.1).
    if (ready && s.tx.end > s.tx.next) {
      if (s.tx.next >= s.tx_limit && s.blocked_at != s.tx_limit) {
        s.blocked_at = s.tx_limit;
        s.blocked_pending = true;
        say_blocked(); // in this packet, behind the window's last bytes, when it has room
      }
      if (tx_data_ >= tx_max_data_ && data_blocked_at_ != tx_max_data_) {
        data_blocked_at_ = tx_max_data_;
        data_blocked_pending_ = true;
      }
    }
    if (s.tx.next == s.tx.end && !s.tx.has_lost() && !s.fin_pending) {
      s.flush = false;
      if (s.fin && s.tx_state == send_state::send)
        s.tx_state = send_state::data_sent;
    }
  }
  rr_ = (rr_ + 1) % n;
}

std::uint64_t connection::streams_allowed(bool uni) const noexcept {
  return uni ? peer_closed_uni_ + cfg_.max_streams_uni : peer_closed_bidi_ + cfg_.max_streams_bidi;
}

void connection::owe_streams(bool uni) noexcept {
  const std::uint64_t told = uni ? local_max_uni_ : local_max_bidi_;
  const std::uint64_t left = told - (uni ? next_peer_uni_ : next_peer_bidi_);
  if (streams_allowed(uni) > told &&
      (left < (uni ? cfg_.max_streams_uni : cfg_.max_streams_bidi) - left ||
       (uni ? peer_blocked_uni_ : peer_blocked_bidi_)))
    (uni ? max_streams_uni_pending_ : max_streams_bidi_pending_) = true;
}

// The peer may have opened streams that it has sent nothing on yet, so its word counts.
void connection::on_streams_blocked(const frame& f) noexcept {
  const bool uni = f.type == frame_type::streams_blocked_uni;
  if (f.value < (uni ? local_max_uni_ : local_max_bidi_))
    return; // it crossed the MAX_STREAMS that ends it
  (uni ? peer_blocked_uni_ : peer_blocked_bidi_) = true;
  owe_streams(uni);
}

void connection::add_max_streams(builder& b, bool uni) noexcept {
  const std::uint64_t limit = streams_allowed(uni);
  if (b.full() || !b.put([&](writer& w) {
        write_max_streams(w, uni ? stream_kind::uni : stream_kind::bidi, limit);
      }))
    return;
  b.note(uni ? detail::frame_kind::max_streams_uni : detail::frame_kind::max_streams_bidi);
  (uni ? local_max_uni_ : local_max_bidi_) = limit;
  (uni ? max_streams_uni_pending_ : max_streams_bidi_pending_) = false;
  (uni ? peer_blocked_uni_ : peer_blocked_bidi_) = false;
  if (streams_allowed(!uni) == (uni ? local_max_bidi_ : local_max_uni_))
    credit_since_ = instant::max();
}

void connection::add_frames(builder& b, level l, std::size_t p, bool probe) noexcept {
  auto& s = spaces_[lvl(l)];
  if (state_ == conn_state::closing) {
    // 10.2.3: an application close outside 1-RTT is a transport close with
    // APPLICATION_ERROR and no reason.
    const bool app_frame = close_.app && l == level::application;
    const std::uint64_t code = close_.app && !app_frame
                                   ? static_cast<std::uint64_t>(transport_error::application_error)
                                   : close_.code;
    const auto reason = app_frame
                            ? std::span<const std::byte>(close_reason_.data(), close_reason_len_)
                            : std::span<const std::byte>{};
    (void)b.put(
        [&](writer& w) { write_connection_close(w, app_frame, code, close_.frame, reason); });
    return;
  }
  if (mem_.larger != nullptr && mem_.larger->now_.sending) {
    b.w.u8(static_cast<std::uint8_t>(frame_type::ping)); // and padding: it may well be lost (14.4)
    b.eliciting = true;
    return;
  }
  // Not where a path is only probed: nobody may be there to read it.
  if (!probe && !s.received.empty() && (s.ack_pending || s.unacked_eliciting > 0))
    write_ack_frame(b, l, now_);
  auto& pa = paths_[p];
  if (l == level::application) {
    if (pa.response_pending &&
        b.put([&](writer& w) { write_path_frame(w, frame_type::path_response, pa.response); })) {
      pa.response_pending = false;
      b.eliciting = true;
    }
    if (pa.challenge_pending && b.put([&](writer& w) {
          write_path_frame(w, frame_type::path_challenge,
                           pa.challenges[(pa.challenged - 1) % pa.challenges.size()]);
        })) {
      pa.challenge_pending = false;
      b.eliciting = true;
    }
  }
  if (probe || !b.cwnd_ok)
    return;
  if (l == level::application) {
    using detail::frame_kind;
    if (handshake_done_pending_ && !b.full() &&
        b.put([](writer& w) { w.u8(static_cast<std::uint8_t>(frame_type::handshake_done)); })) {
      b.note(frame_kind::handshake_done);
      handshake_done_pending_ = false;
    }
    if (max_data_pending_ && !b.full() &&
        b.put([&](writer& w) { write_max_data(w, rx_max_data_); })) {
      b.note(frame_kind::max_data);
      max_data_pending_ = false;
    }
    if (data_blocked_pending_ && !b.full() &&
        b.put([&](writer& w) { write_data_blocked(w, data_blocked_at_); })) {
      b.note(frame_kind::data_blocked, 0, data_blocked_at_);
      data_blocked_pending_ = false;
    }
    if (max_streams_bidi_pending_)
      add_max_streams(b, false);
    if (max_streams_uni_pending_)
      add_max_streams(b, true);
    if (streams_blocked_bidi_pending_ && !b.full() &&
        b.put([&](writer& w) { write_streams_blocked(w, stream_kind::bidi, peer_max_bidi_); })) {
      b.note(frame_kind::streams_blocked_bidi);
      streams_blocked_bidi_pending_ = false;
    }
    if (streams_blocked_uni_pending_ && !b.full() &&
        b.put([&](writer& w) { write_streams_blocked(w, stream_kind::uni, peer_max_uni_); })) {
      b.note(frame_kind::streams_blocked_uni);
      streams_blocked_uni_pending_ = false;
    }
    for (auto& c : local_cids_) {
      if (!c.live || !c.announce || b.full())
        continue;
      if (b.put([&](writer& w) { write_new_connection_id(w, c.seq, 0, c.cid.bytes(), c.token); })) {
        b.note(frame_kind::new_connection_id, c.seq);
        c.announce = false;
      }
    }
    // Retirements stay tracked until acknowledged (on_retire_acked).
    for (std::size_t i = 0; i < retire_count_ && !b.full(); ++i) {
      auto& r = retires_[i];
      if (r.queued && b.put([&](writer& w) { write_retire_connection_id(w, r.seq); })) {
        b.note(frame_kind::retire_connection_id, r.seq);
        r.queued = false;
      }
    }
  }
  (void)add_crypto(b, l);
  if (l == level::application) {
    add_stream_frames(b);
    // The peer acknowledges this packet anyway, so credit that is not urgent goes with it. Once
    // it has waited, it goes with an ACK alone too, which costs the peer an acknowledgement.
    if (b.eliciting || credit_since_ <= now_ - credit_rides_after) {
      if (streams_allowed(false) > local_max_bidi_)
        add_max_streams(b, false);
      if (streams_allowed(true) > local_max_uni_)
        add_max_streams(b, true);
    }
  }
  if (s.probe && (!b.eliciting || (role_ == role::client && b.only_ids())) &&
      b.put([](writer& w) { w.u8(static_cast<std::uint8_t>(frame_type::ping)); }))
    b.eliciting = true;
}

// ---------------------------------------------------------------------------------------
// Acknowledgements and loss (the sent-packet records are in records.cpp)

void connection::on_packet_acked(level l, detail::sent_packet& p) noexcept {
  using detail::frame_kind;
  auto& sp = spaces_[lvl(l)];
  for (std::size_t i = 0; i < p.nframes; ++i) {
    const auto& f = p.frames[i];
    if (f.kind == frame_kind::crypto) {
      stats_.range_overflows += !sp.ctx.on_ack(f.offset, f.offset + f.len);
      ticket_acked();
      continue;
    }
    if (f.kind == frame_kind::retire_connection_id) {
      on_retire_acked(f.id);
      continue;
    }
    auto* s = find_stream(f.id);
    if (!s)
      continue;
    if (f.kind == frame_kind::stream) {
      if (f.len && !s->tx.on_ack(f.offset, f.offset + f.len))
        ++stats_.range_overflows;
      s->fin_acked |= f.fin;
      ring_moved(s, now_);
      give(*s, detail::ring_end::acknowledged);
      if (s->was_blocked && s->tx.room() > 0)
        s->ev_writable = true;
      if (s->fin && s->fin_acked && s->tx.base >= s->fin_at &&
          (s->tx_state == detail::send_state::send ||
           s->tx_state == detail::send_state::data_sent)) {
        s->tx_state = detail::send_state::data_recvd;
        maybe_free(*s);
      }
    } else if (f.kind == frame_kind::reset_stream) {
      s->tx_state = detail::send_state::reset_recvd;
      maybe_free(*s);
    } else if (f.kind == frame_kind::stop_sending) {
      maybe_free(*s);
    }
  }
  if (p.ack_largest != none) {
    // 13.2.4: the peer has our ACK up to there; stop repeating it.
    sp.received.remove_below(p.ack_largest + 1);
    if (p.ack_largest + 1 > sp.floor)
      sp.floor = p.ack_largest + 1;
  }
  if (new_reno* const window = window_of(p); window != nullptr && p.in_flight)
    window->on_acked(p.size, p.time, acked_app_limited_);
  if (p.ack_eliciting && sp.ack_eliciting_in_flight)
    --sp.ack_eliciting_in_flight;
  p.live = false;
}

void connection::on_packet_lost(level l, detail::sent_packet& p) noexcept {
  auto& sp = spaces_[lvl(l)];
  ++stats_.lost_packets;
  if (new_reno* const window = window_of(p); window != nullptr && p.in_flight)
    window->on_lost(p.size);
  if (p.ack_eliciting && sp.ack_eliciting_in_flight)
    --sp.ack_eliciting_in_flight;
  p.live = false;
  requeue(l, p);
}

bool connection::on_ack(level l, const frame& f, instant now) noexcept {
  auto& s = spaces_[lvl(l)];
  const std::uint64_t largest = f.acks.largest();
  if (s.largest_sent == none || largest > s.largest_sent) {
    // 13.1: an acknowledgement of a packet we never sent.
    fail(transport_error::protocol_violation, static_cast<std::uint64_t>(f.type));
    return false;
  }
  const bool largest_new = s.largest_acked == none || largest > s.largest_acked;
  if (largest_new)
    s.largest_acked = largest;
  acked_app_limited_ = !cwnd_limited_ && cc_.in_flight() < cc_.window() / 2;
  const std::size_t size = s.ring.size();
  std::size_t i = s.count;
  bool newest_found = false, eliciting = false, current_phase = false;
  std::uint64_t newest_pn = 0;
  instant newest_time{};
  f.acks.for_each([&](std::uint64_t lo, std::uint64_t hi) {
    while (i > 0) {
      auto& rec = s.ring[(s.head + i - 1) % size];
      if (rec.pn > hi) {
        --i;
        continue;
      }
      if (rec.pn < lo)
        break;
      if (rec.live) {
        if (!newest_found) {
          newest_found = true;
          newest_pn = rec.pn;
          newest_time = rec.time;
        }
        eliciting |= rec.ack_eliciting;
        current_phase |= rec.pn >= phase_start_pn_;
        if (mem_.larger != nullptr)
          mem_.larger->calls_.acked(*this, rec);
        on_packet_acked(l, rec);
      }
      --i;
    }
    return i > 0;
  });
  // RFC 9002 5.1: the largest newly acknowledged, and something ack-eliciting with it. An
  // ACK-only largest is timed from the ack_only ring.
  bool sample = newest_found && newest_pn == largest;
  if (largest_new) {
    instant sent{};
    if (take_ack_only(s, largest, sent)) {
      newest_time = sent;
      sample = true;
    } else if (!sample && eliciting) {
      ++stats_.missed_rtt_samples;
    }
  }
  // 9.4: not one that went to another host. Only 1-RTT packets can have.
  if (sample && eliciting && (l != level::application || largest >= epoch_from_)) {
    duration delay = duration::zero();
    if (l == level::application) {
      const std::uint64_t exp = peer_tp_applied_ ? peer_tp_.ack_delay_exponent : 3;
      const std::uint64_t us =
          f.ack_delay > (std::uint64_t{1} << 40) ? std::uint64_t{1} << 40 : f.ack_delay;
      delay = time::microseconds(static_cast<std::int64_t>(
          us << exp > (std::uint64_t{1} << 50) ? std::uint64_t{1} << 50 : us << exp));
    }
    const duration max_delay = time::milliseconds(
        static_cast<std::int64_t>(peer_tp_applied_ ? peer_tp_.max_ack_delay_ms : 25));
    rtt_.update(now - newest_time, delay, max_delay, confirmed_, now);
  }
  if (l == level::application && current_phase)
    update_unacked_ = false;
  if (l == level::handshake && role_ == role::client)
    handshake_ack_received_ = true;
  if (newest_time > paths_[active_].challenge_began) // somebody hears us there again
    paths_[active_].doubtful = false;
  detect_lost(l, now);
  if (peer_completed_address_validation())
    pto_count_ = 0;
  cwnd_limited_ = false;
  compact(s);
  set_loss_timer(now);
  return true;
}

void connection::detect_lost(level l, instant now) noexcept {
  auto& s = spaces_[lvl(l)];
  s.loss_time = instant::max();
  if (s.largest_acked == none)
    return;
  const duration delay = rtt_.loss_delay();
  const instant lost_before = now - delay;
  const std::size_t size = s.ring.size();
  bool any_lost = false;
  instant last_lost{};
  // Persistent congestion (RFC 9002 7.6.2): two lost ack-eliciting packets, sent after
  // the first RTT sample, more than the period apart, with nothing between them
  // acknowledged. Packets we keep no record of (ACK-only ones) do not break the run; a
  // record no longer live between them (acknowledged, or settled earlier) does.
  const duration max_delay = time::milliseconds(
      static_cast<std::int64_t>(peer_tp_applied_ ? peer_tp_.max_ack_delay_ms : 0));
  const duration pc = (rtt_.smoothed() + std::max(rtt_.variance() * 4, granularity) + max_delay) *
                      persistent_congestion_threshold;
  bool persistent = false, run = false;
  instant run_start{};
  for (std::size_t i = 0; i < s.count; ++i) {
    auto& rec = s.ring[(s.head + i) % size];
    if (!rec.live) {
      run = false;
      continue;
    }
    if (rec.pn > s.largest_acked)
      break;
    if (rec.time <= lost_before || s.largest_acked >= rec.pn + packet_threshold) {
      if (mem_.larger != nullptr && mem_.larger->calls_.lost(*this, rec)) {
        on_packet_lost(l, rec); // and nothing of the path's load (9000 14.4)
        continue;
      }
      const bool here = rec.epoch == epoch_; // a loss elsewhere says nothing of this path (9.4)
      if (rec.in_flight && here) {
        any_lost = true;
        last_lost = std::max(last_lost, rec.time);
      }
      if (!here || !rtt_.has_sample() || rec.time <= rtt_.first_sample()) {
        run = false;
      } else if (rec.ack_eliciting) {
        if (run) {
          if (rec.time - run_start > pc)
            persistent = true;
        } else {
          run = true;
          run_start = rec.time;
        }
      }
      on_packet_lost(l, rec);
    } else {
      run = false;
      s.loss_time = std::min(s.loss_time, rec.time + delay);
    }
  }
  if (any_lost)
    cc_.on_congestion_event(last_lost, now);
  if (persistent) {
    cc_.on_persistent_congestion();
    ++stats_.persistent_congestions;
  }
  compact(s);
}

duration connection::pto() const noexcept {
  const duration max_delay = time::milliseconds(
      static_cast<std::int64_t>(peer_tp_applied_ ? peer_tp_.max_ack_delay_ms : 0));
  return rtt_.pto_base() + max_delay;
}

void connection::set_loss_timer(instant now) noexcept {
  instant t = instant::max();
  for (const auto& s : spaces_)
    if (!s.discarded && s.loss_time < t)
      t = s.loss_time;
  if (t != instant::max()) {
    loss_timer_ = t;
    return;
  }
  if (role_ == role::server && amp_budget(active_) < least_datagram) {
    loss_timer_ = instant::max(); // nothing could be sent (RFC 9002 6.2.2.1)
    return;
  }
  std::uint64_t in_flight = 0;
  for (const auto& s : spaces_)
    in_flight += s.discarded ? 0 : s.ack_eliciting_in_flight;
  if (in_flight == 0 && peer_completed_address_validation()) {
    loss_timer_ = instant::max();
    return;
  }
  const std::int64_t backoff = std::int64_t{1} << std::min<std::uint32_t>(pto_count_, 30);
  duration d = rtt_.pto_base() * backoff;
  if (in_flight == 0) {
    loss_timer_ = now + d; // the client's anti-deadlock probe (6.2.2.1)
    return;
  }
  for (std::size_t i = 0; i < level_count; ++i) {
    const auto& s = spaces_[i];
    if (s.discarded || s.ack_eliciting_in_flight == 0)
      continue;
    if (i == lvl(level::application)) {
      if (!confirmed_)
        break;
      const duration md = time::milliseconds(
          static_cast<std::int64_t>(peer_tp_applied_ ? peer_tp_.max_ack_delay_ms : 0));
      d += md * backoff;
    }
    t = std::min(t, s.last_ack_eliciting + d);
  }
  loss_timer_ = t;
}

void connection::on_loss_timer(instant now) noexcept {
  std::size_t best = level_count;
  instant t = instant::max();
  for (std::size_t i = 0; i < level_count; ++i)
    if (!spaces_[i].discarded && spaces_[i].loss_time < t) {
      t = spaces_[i].loss_time;
      best = i;
    }
  if (best != level_count) {
    detect_lost(static_cast<level>(best), now);
    set_loss_timer(now);
    return;
  }
  std::uint64_t in_flight = 0;
  for (const auto& s : spaces_)
    in_flight += s.discarded ? 0 : s.ack_eliciting_in_flight;
  if (in_flight == 0) {
    // Anti-deadlock: a Handshake packet proves the address, a padded Initial earns credit.
    auto& h = spaces_[lvl(level::handshake)];
    (!h.discarded && h.write->valid() ? h : spaces_[0]).probe = true;
  } else {
    // The space whose PTO came first: send its oldest data again, or a PING.
    std::size_t ps = level_count;
    instant pt = instant::max();
    for (std::size_t i = 0; i < level_count; ++i) {
      const auto& s = spaces_[i];
      if (s.discarded || s.ack_eliciting_in_flight == 0)
        continue;
      if (i == lvl(level::application) && !confirmed_)
        break;
      if (s.last_ack_eliciting < pt) {
        pt = s.last_ack_eliciting;
        ps = i;
      }
    }
    if (ps == level_count)
      ps = spaces_[0].ack_eliciting_in_flight && !spaces_[0].discarded ? 0 : 1;
    auto& s = spaces_[ps];
    for (std::size_t i = 0; i < s.count; ++i) {
      const auto& rec = s.ring[(s.head + i) % s.ring.size()];
      if (rec.live && rec.ack_eliciting &&
          (mem_.larger == nullptr || !mem_.larger->is_probe(rec))) {
        // Unanswered, it may lie behind more gaps than the peer remembers (buffer_ranges).
        requeue(static_cast<level>(ps), rec, pto_count_ != 0);
        break;
      }
    }
    s.probe = true;
  }
  ++pto_count_;
  ++stats_.pto_count;
  set_loss_timer(now);
}

bool connection::update_keys() noexcept {
  auto& s = spaces_[lvl(level::application)];
  if (!confirmed_ || update_unacked_ || write_phase_ != read_phase_ || !app_write_.valid())
    return false;
  packet_key nw;
  if (!app_write_.next(nw))
    return false;
  app_write_ = std::move(nw);
  write_phase_ = !write_phase_;
  phase_start_pn_ = s.next_pn;
  packets_in_phase_ = 0;
  update_unacked_ = true;
  ++stats_.key_updates;
  return true;
}

} // namespace vtr::quic
