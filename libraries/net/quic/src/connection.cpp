// The QUIC connection: setup, receiving (packets, frames, TLS), streams, closing and
// timers. Sending and loss recovery are in send.cpp.
#include <algorithm>
#include <new>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/quic/connection.hpp>

namespace vtr::quic {

namespace {
constexpr std::size_t lvl(level l) noexcept { return static_cast<std::size_t>(l); }
constexpr std::uint64_t none = ~std::uint64_t{0};
} // namespace

// ---------------------------------------------------------------------------------------
// Setup

connection::connection(const connection_memory& mem) noexcept : sink_(*this), mem_(mem) {
  for (std::size_t l = 0; l < level_count; ++l) {
    spaces_[l].ring = mem_.sent[l];
    spaces_[l].ctx.reset(mem_.crypto_tx[l].data(),
                         static_cast<std::uint32_t>(mem_.crypto_tx[l].size()));
    spaces_[l].crx.reset(mem_.crypto_rx[l].data(),
                         static_cast<std::uint32_t>(mem_.crypto_rx[l].size()));
    for (auto& p : spaces_[l].ring)
      p = detail::sent_packet{};
  }
  for (auto& s : mem_.streams) {
    std::byte* t = s.tx.mem;
    std::byte* r = s.rx.mem;
    const std::uint32_t tc = s.tx.cap, rc = s.rx.cap;
    s = detail::stream_slot{};
    s.tx.reset(t, tc);
    s.rx.reset(r, rc);
  }
}

void connection::reset() noexcept {
  const connection_memory m = mem_;
  this->~connection();
  ::new (static_cast<void*>(this)) connection(m);
}

bool connection::make_cid(connection_id& out) noexcept {
  out.resize(cfg_.local_cid_length);
  if (cfg_.local_cid_length == 0)
    return true;
  return cfg_.entropy.fill(out.data());
}

void stateless_reset_token(std::span<const std::byte, 32> key, std::span<const std::byte> cid,
                           std::span<std::byte, reset_token_size> out) noexcept {
  crypto::hmac<crypto::sha256> m(key);
  constexpr char label[] = "vtr quic reset";
  m.update(std::span(reinterpret_cast<const std::byte*>(label), sizeof label - 1));
  m.update(cid);
  auto d = m.finish();
  std::copy_n(d.begin(), reset_token_size, out.begin());
  crypto::wipe(d);
}

void connection::reset_token(std::span<const std::byte> cid,
                             std::span<std::byte, reset_token_size> out) const noexcept {
  stateless_reset_token(cfg_.static_key, cid, out);
}

bool connection::start_common(const config& cfg, tls_session& tls, const path_address& peer,
                              instant now) noexcept {
  if (state_ != conn_state::idle)
    return false;
  const bool cid_ok = (cfg.local_cid_length == 0 && role_ == role::client) ||
                      (cfg.local_cid_length >= 4 && cfg.local_cid_length <= max_cid_length);
  if (!cid_ok || cfg.max_datagram_size < min_initial_datagram || cfg.max_datagram_size > 16384 ||
      cfg.active_connection_id_limit < 2 || cfg.active_connection_id_limit > max_peer_cids ||
      cfg.ack_delay_exponent > 20 || cfg.max_ack_delay >= time::milliseconds(1 << 14) ||
      cfg.max_data > max_varint || cfg.handshake_timeout < duration::zero() ||
      cfg.max_streams_bidi + cfg.max_streams_uni > mem_.streams.size() || mem_.streams.empty())
    return false;
  cfg_ = cfg;
  tls_ = &tls;
  now_ = now;
  handshake_deadline_ =
      cfg_.handshake_timeout == duration::zero() ? instant::max() : now + cfg_.handshake_timeout;
  cc_.reset(cfg_.max_datagram_size);
  paths_[0] = path{};
  paths_[0].live = true;
  paths_[0].addr = peer;
  paths_[0].verified = true;
  // A client has nothing to prove about the server's address (8.1 limits servers).
  paths_[0].validated = role_ == role::client;
  if (!make_cid(local_cids_[0].cid))
    return false;
  local_cids_[0].live = true;
  local_cids_[0].seq = 0;
  reset_token(local_cids_[0].cid.bytes(), local_cids_[0].token);
  next_local_seq_ = 1;
  rx_max_data_ = cfg_.max_data;
  local_max_bidi_ = cfg_.max_streams_bidi;
  local_max_uni_ = cfg_.max_streams_uni;
  return true;
}

bool connection::encode_local_parameters() noexcept {
  transport_parameters tp;
  tp.max_idle_timeout_ms = static_cast<std::uint64_t>(cfg_.idle_timeout.count_ms());
  tp.max_udp_payload_size = cfg_.max_datagram_size;
  tp.initial_max_data = cfg_.max_data;
  const std::uint64_t window = mem_.streams[0].rx.cap;
  tp.initial_max_stream_data_bidi_local = window;
  tp.initial_max_stream_data_bidi_remote = window;
  tp.initial_max_stream_data_uni = window;
  tp.initial_max_streams_bidi = cfg_.max_streams_bidi;
  tp.initial_max_streams_uni = cfg_.max_streams_uni;
  tp.ack_delay_exponent = cfg_.ack_delay_exponent;
  tp.max_ack_delay_ms = static_cast<std::uint64_t>(cfg_.max_ack_delay.count_ms());
  tp.disable_active_migration = cfg_.disable_active_migration;
  tp.active_connection_id_limit = cfg_.active_connection_id_limit;
  tp.has_initial_scid = true;
  tp.initial_scid = local_cids_[0].cid;
  if (role_ == role::server) {
    tp.has_original_dcid = true;
    tp.original_dcid = odcid_;
    tp.has_reset_token = true;
    tp.reset_token = local_cids_[0].token;
    if (retried_) {
      tp.has_retry_scid = true;
      tp.retry_scid = retry_scid_;
    }
  }
  local_tp_len_ = encode_transport_parameters(tp, role_, local_tp_);
  if (local_tp_len_ == 0)
    return false;
  tls_->set_transport_parameters(std::span(local_tp_.data(), local_tp_len_));
  return true;
}

bool connection::connect(const config& cfg, tls_session& tls, const path_address& peer,
                         instant now) noexcept {
  role_ = role::client;
  if (!start_common(cfg, tls, peer, now))
    return false;
  // The first DCID: 8 unpredictable bytes (RFC 9000 7.2).
  odcid_.resize(8);
  if (!cfg_.entropy.fill(odcid_.data()))
    return false;
  initial_dcid_ = odcid_;
  peer_cids_[0] = peer_cid{};
  peer_cids_[0].live = peer_cids_[0].used = true;
  peer_cids_[0].cid = odcid_;
  initial_keys(odcid_.bytes(), role_, spaces_[0].read, spaces_[0].write, cfg_.cpu);
  if (!encode_local_parameters())
    return false;
  state_ = conn_state::handshaking;
  restart_idle(now);
  if (const auto st = tls_->start(sink_); !st) {
    fail(st.error());
    return false;
  }
  set_loss_timer(now);
  return true;
}

bool connection::accept(const config& cfg, tls_session& tls, const accept_info& info,
                        const path_address& peer, instant now) noexcept {
  role_ = role::server;
  if (info.dcid.size() > max_cid_length || info.scid.size() > max_cid_length ||
      info.odcid.size() > max_cid_length)
    return false;
  odcid_ = connection_id(info.odcid);
  initial_dcid_ = connection_id(info.dcid);
  retried_ = info.retried;
  if (retried_)
    retry_scid_ = initial_dcid_;
  if (!start_common(cfg, tls, peer, now))
    return false;
  paths_[0].validated = info.address_validated;
  peer_initial_scid_ = connection_id(info.scid);
  peer_cids_[0] = peer_cid{};
  peer_cids_[0].live = peer_cids_[0].used = true;
  peer_cids_[0].cid = peer_initial_scid_;
  initial_keys(info.dcid, role_, spaces_[0].read, spaces_[0].write, cfg_.cpu);
  if (!encode_local_parameters())
    return false;
  state_ = conn_state::handshaking;
  restart_idle(now);
  if (const auto st = tls_->start(sink_); !st) {
    fail(st.error());
    return false;
  }
  return true;
}

bool connection::owns_cid(std::span<const std::byte> dcid) const noexcept {
  if (state_ == conn_state::idle || state_ == conn_state::closed)
    return false;
  for (const auto& c : local_cids_)
    if (c.live && c.cid == dcid)
      return true;
  return role_ == role::server && !confirmed_ && initial_dcid_ == dcid;
}

// ---------------------------------------------------------------------------------------
// The TLS sink

bool connection::sink::write_handshake(level l, std::span<const std::byte> data) noexcept {
  auto& s = c_->spaces_[lvl(l)];
  if (s.discarded || s.ctx.room() < data.size())
    return false;
  (void)s.ctx.write(data);
  return true;
}

bool connection::sink::set_write_secret(level l, cipher_suite s,
                                        std::span<const std::byte> secret) noexcept {
  if (l == level::initial)
    return false;
  auto& sp = c_->spaces_[lvl(l)];
  if (sp.discarded)
    return false;
  return sp.write.install(s, secret, c_->cfg_.cpu);
}

bool connection::sink::set_read_secret(level l, cipher_suite s,
                                       std::span<const std::byte> secret) noexcept {
  if (l == level::initial)
    return false;
  auto& sp = c_->spaces_[lvl(l)];
  if (sp.discarded || !sp.read.install(s, secret, c_->cfg_.cpu))
    return false;
  if (l == level::application)
    return sp.read.next(c_->next_read_);
  return true;
}

// ---------------------------------------------------------------------------------------
// Receiving

std::size_t connection::find_path(const path_address& a, std::uint8_t local) const noexcept {
  for (std::size_t i = 0; i < paths_.size(); ++i)
    if (paths_[i].live && paths_[i].addr == a && paths_[i].local == local)
      return i;
  return paths_.size();
}

std::size_t connection::add_path(const path_address& a, std::uint8_t local) noexcept {
  const std::size_t i = 1 - active_;
  paths_[i] = path{};
  paths_[i].live = true;
  paths_[i].addr = a;
  paths_[i].local = local;
  paths_[i].peer_cid = paths_[active_].peer_cid;
  return i;
}

bool connection::check_reset_token(std::span<const std::byte> d) const noexcept {
  if (d.size() < min_stateless_reset)
    return false;
  const auto tail = d.last(reset_token_size);
  bool hit = false;
  for (const auto& c : peer_cids_)
    if (c.live && c.used && c.has_token)
      hit |= crypto::equal(c.token, tail);
  return hit;
}

void connection::receive(std::span<std::byte> d, const path_address& from, std::uint8_t local,
                         instant now) noexcept {
  now_ = now;
  if (state_ == conn_state::idle || state_ == conn_state::closed || state_ == conn_state::draining)
    return;
  ++stats_.datagrams_received;
  stats_.bytes_received += d.size();
  if (state_ == conn_state::closing) {
    // Answer with CONNECTION_CLOSE again, at most once per doubling of what arrives
    // (10.2.1).
    if (++close_responses_ >= close_trigger_) {
      close_pending_ = true;
      close_trigger_ *= 2;
    }
    return;
  }
  if (role_ == role::server && !d.empty() && is_long_header(d[0]) && d.size() >= 5 &&
      ((static_cast<std::uint8_t>(d[0]) >> 4) & 3) == 0 && d.size() < min_initial_datagram) {
    ++stats_.short_initials;
    return;
  }
  std::size_t p = find_path(from, local);
  path saved{};
  bool tentative = false;
  std::size_t fresh = peer_cids_.size(); // a peer ID the tentative path took
  bool processed = false;
  std::size_t off = 0;
  std::span<const std::byte> first_dcid;
  bool first = true;
  while (off < d.size() && state_ != conn_state::closed && state_ != conn_state::draining &&
         state_ != conn_state::closing) {
    header h;
    const auto st = parse_header(d.subspan(off), cfg_.local_cid_length, h);
    if (st != header_status::ok) {
      ++stats_.malformed;
      break;
    }
    if (first)
      first_dcid = h.dcid;
    else if (!std::equal(h.dcid.begin(), h.dcid.end(), first_dcid.begin(), first_dcid.end())) {
      ++stats_.wrong_cid;
      break; // 12.2: a coalesced packet with another DCID is dropped
    }
    first = false;
    const auto pkt = d.subspan(off, h.length);
    off += h.length;
    if (h.type == packet_type::version_negotiation) {
      on_version_negotiation(h);
      break;
    }
    if (h.type == packet_type::retry) {
      on_retry(pkt, h);
      break;
    }
    if (h.type == packet_type::unknown_version || h.type == packet_type::zero_rtt) {
      ++stats_.unsupported;
      continue;
    }
    if (p == paths_.size()) {
      // A new address: a client knows only its server's; a server follows a peer only
      // after the handshake is confirmed (9) and only if it allowed migration.
      if (role_ == role::client || !confirmed_ || cfg_.disable_active_migration ||
          h.type != packet_type::one_rtt) {
        ++stats_.migration_refused;
        break;
      }
      // Tentatively: a packet that does not decrypt must not cost the other path.
      saved = paths_[1 - active_];
      p = add_path(from, local);
      fresh = choose_path_cid(p, h.dcid);
      if (fresh == peer_cids_.size() + 1) {
        // 9.5: the peer moved on purpose (a new DCID) and we have no ID of its left to
        // send with but the one in use: we do not follow.
        paths_[p] = saved;
        p = paths_.size();
        ++stats_.migration_refused;
        break;
      }
      tentative = true;
    }
    if (process_packet(pkt, h, p, now))
      processed = true;
  }
  // A packet that authenticated and then broke a rule (we are closing) still counts
  // toward the 3x allowance, so the CONNECTION_CLOSE can be sent (8.1).
  const bool authenticated = processed || state_ == conn_state::closing;
  if (tentative && !authenticated) {
    paths_[p] = saved;
    if (fresh < peer_cids_.size())
      peer_cids_[fresh].used = false;
  }
  if (authenticated) {
    paths_[p].received += d.size();
  } else if (state_ != conn_state::draining && state_ != conn_state::closed &&
             state_ != conn_state::closing && check_reset_token(d)) {
    ++stats_.stateless_resets;
    close_ = close_info{};
    close_.local = false;
    close_.reset = true;
    enter_draining(now);
  }
}

void connection::on_version_negotiation(const header& h) noexcept {
  // 6.2: only a client, only before any other packet from the server, and only one that
  // echoes our connection IDs and does not list the version we used.
  if (role_ != role::client || got_server_packet_ || retried_ || !(local_cids_[0].cid == h.dcid) ||
      !(odcid_ == h.scid)) {
    ++stats_.unsupported;
    return;
  }
  for (std::size_t i = 0; i + 4 <= h.versions.size(); i += 4) {
    const std::uint32_t v =
        (std::uint32_t(h.versions[i]) << 24) | (std::uint32_t(h.versions[i + 1]) << 16) |
        (std::uint32_t(h.versions[i + 2]) << 8) | std::uint32_t(h.versions[i + 3]);
    if (v == version_1) {
      ++stats_.unsupported;
      return;
    }
  }
  close_ = close_info{};
  close_.local = false;
  close_.version_negotiation = true;
  closed_event_ = true;
  finish();
}

void connection::on_retry(std::span<const std::byte> pkt, const header& h) noexcept {
  // 17.2.5.2: one Retry, before any other packet from the server, with a valid tag and
  // a token, and a new connection ID.
  if (role_ != role::client || retried_ || got_server_packet_ || h.token.empty() ||
      h.token.size() > retry_token_.size() || !(local_cids_[0].cid == h.dcid) ||
      initial_dcid_ == h.scid || !verify_retry(pkt, odcid_.bytes())) {
    ++stats_.unsupported;
    return;
  }
  retried_ = true;
  retry_scid_ = connection_id(h.scid);
  initial_dcid_ = retry_scid_;
  peer_cids_[0].cid = retry_scid_;
  std::copy(h.token.begin(), h.token.end(), retry_token_.begin());
  retry_token_len_ = h.token.size();
  auto& s = spaces_[0];
  initial_keys(initial_dcid_.bytes(), role_, s.read, s.write, cfg_.cpu);
  // Everything sent in Initial packets goes again in new ones (the packet numbers go
  // on); it was not lost to congestion.
  for (std::size_t i = 0; i < s.count; ++i) {
    auto& rec = s.ring[(s.head + i) % s.ring.size()];
    if (!rec.live)
      continue;
    requeue(level::initial, rec);
    if (rec.in_flight)
      cc_.on_discarded(rec.size);
    rec.live = false;
  }
  s.head = s.count = 0;
  s.ack_eliciting_in_flight = 0;
  s.loss_time = instant::max();
  pto_count_ = 0;
  set_loss_timer(now_);
}

bool connection::process_packet(std::span<std::byte> pkt, const header& h, std::size_t p,
                                instant now) noexcept {
  const level l = h.type == packet_type::initial     ? level::initial
                  : h.type == packet_type::handshake ? level::handshake
                                                     : level::application;
  auto& s = spaces_[lvl(l)];
  if (!owns_cid(h.dcid)) {
    ++stats_.wrong_cid;
    return false;
  }
  // 7.2: once the client has the server's SCID, packets with another are dropped; the
  // server holds the client's from its first Initial.
  if (l != level::application && (got_server_packet_ || role_ == role::server) &&
      !(peer_initial_scid_ == h.scid)) {
    ++stats_.wrong_cid;
    return false;
  }
  if (s.discarded || !s.read.valid() ||
      (l == level::application && role_ == role::server && !complete_)) {
    ++stats_.no_keys;
    return false;
  }
  // Header protection (RFC 9001 5.4).
  const packet_key* k = &s.read;
  const std::size_t pn_len = unprotect_header(*k, pkt, h.pn_offset);
  if (pn_len == 0 || h.pn_offset + pn_len + aead_tag_size > pkt.size()) {
    ++stats_.malformed;
    return false;
  }
  const auto first = static_cast<std::uint8_t>(pkt[0]);
  std::uint64_t truncated = 0;
  for (std::size_t i = 0; i < pn_len; ++i)
    truncated = (truncated << 8) | static_cast<std::uint8_t>(pkt[h.pn_offset + i]);
  const std::uint64_t pn = decode_packet_number(s.largest_received, truncated, pn_len);
  // Key phase (RFC 9001 6).
  bool next_phase = false;
  if (l == level::application) {
    const bool kp = (first & 0x04) != 0;
    if (kp != read_phase_) {
      if (prev_read_.valid() && pn < phase_first_pn_) {
        k = &prev_read_;
      } else {
        k = &next_read_;
        next_phase = true;
      }
    }
  }
  const std::size_t hdr = h.pn_offset + pn_len;
  auto sealed = pkt.subspan(hdr);
  auto plain = sealed.first(sealed.size() - aead_tag_size);
  if (!k->valid() || !k->open(pn, pkt.first(hdr), sealed, plain)) {
    ++stats_.decrypt_failures;
    if (l != level::initial && ++auth_failures_ >= integrity_limit())
      fail(transport_error::aead_limit_reached);
    return false;
  }
  ++stats_.packets_received;
  // Reserved bits must be zero once protection is off (17.2, 17.3.1).
  if ((first & (is_long_header(pkt[0]) ? 0x0c : 0x18)) != 0) {
    fail(transport_error::protocol_violation);
    return false;
  }
  if (pn < s.floor || s.received.contains(pn)) {
    ++stats_.duplicates;
    return false;
  }
  if (next_phase) {
    if (write_phase_ == read_phase_ && peer_update_unconfirmed_) {
      // A second update before we acknowledged the first (RFC 9001 6.2).
      fail(transport_error::key_update_error);
      return false;
    }
    prev_read_ = std::move(s.read);
    s.read = std::move(next_read_);
    (void)s.read.next(next_read_);
    read_phase_ = !read_phase_;
    phase_first_pn_ = pn;
    prev_read_expiry_ = now + pto() * 3;
    if (write_phase_ != read_phase_) {
      // The peer started it: answer with ours (6.2).
      packet_key nw;
      (void)s.write.next(nw);
      s.write = std::move(nw);
      write_phase_ = read_phase_;
      phase_start_pn_ = s.next_pn;
      packets_in_phase_ = 0;
      peer_update_unconfirmed_ = true;
      peer_update_pn_ = pn;
      ++stats_.key_updates;
    }
  }
  if (role_ == role::client && l == level::initial && !got_server_packet_) {
    got_server_packet_ = true;
    peer_initial_scid_ = connection_id(h.scid);
    peer_cids_[0].cid = peer_initial_scid_;
  }
  if (role_ == role::client && l != level::initial)
    got_server_packet_ = true;
  bool eliciting = false, probing_only = true;
  dropped_fragment_ = false;
  if (!process_frames(l, plain, p, h.dcid, eliciting, probing_only))
    return false;
  if (state_ == conn_state::draining || state_ == conn_state::closed)
    return true;
  if (dropped_fragment_) {
    // Bytes of it were not kept: unacknowledged, it is declared lost and its frames come
    // again (processing them twice is harmless: every frame is idempotent).
    restart_idle(now);
    return true;
  }
  // Record it for acknowledgement.
  s.floor =
      s.received.add_drop_lowest(pn, pn + 1) > s.floor ? s.received.ranges().front().lo : s.floor;
  const bool in_order = s.largest_received == none || pn == s.largest_received + 1;
  if (s.largest_received == none || pn > s.largest_received) {
    s.largest_received = pn;
    s.largest_received_time = now;
  }
  if (eliciting) {
    ++s.unacked_eliciting;
    if (l != level::application || !in_order || s.unacked_eliciting >= 2)
      s.ack_pending = true;
    else if (s.ack_deadline == instant::max())
      s.ack_deadline = now + cfg_.max_ack_delay;
  }
  if (role_ == role::server && l == level::handshake) {
    // A Handshake packet proves the client's address (8.1), and ends Initial (4.9.1).
    paths_[active_].validated = true;
    if (!spaces_[0].discarded)
      discard(level::initial);
  }
  restart_idle(now);
  idle_restart_on_send_ = true;
  if (l == level::application) {
    paths_[p].dcid = connection_id(h.dcid);
    if (!probing_only)
      maybe_migrate(p, pn, h.dcid, now);
  }
  return true;
}

bool connection::process_frames(level l, std::span<const std::byte> payload, std::size_t p,
                                std::span<const std::byte> dcid, bool& eliciting,
                                bool& probing_only) noexcept {
  reader r(payload);
  if (r.empty()) {
    fail(transport_error::protocol_violation); // a packet with no frames (12.4)
    return false;
  }
  while (!r.empty()) {
    frame f;
    if (const auto e = parse_frame(r, f); e != transport_error::no_error) {
      fail(e, f.wire_type);
      return false;
    }
    const auto ft = f.wire_type;
    // Frames allowed in Initial and Handshake packets (12.4, table 3).
    if (l != level::application && f.type != frame_type::padding && f.type != frame_type::ping &&
        f.type != frame_type::ack && f.type != frame_type::ack_ecn &&
        f.type != frame_type::crypto && f.type != frame_type::connection_close) {
      fail(transport_error::protocol_violation, ft);
      return false;
    }
    eliciting |= is_ack_eliciting(f.type);
    probing_only &= is_probing(f.type);
    bool ok = true;
    switch (f.type) {
    case frame_type::padding:
    case frame_type::ping:
      break;
    case frame_type::ack:
    case frame_type::ack_ecn:
      ok = on_ack(l, f, now_);
      break;
    case frame_type::crypto:
      ok = on_crypto(l, f);
      break;
    case frame_type::new_token:
      if (role_ == role::server) {
        fail(transport_error::protocol_violation, ft);
        ok = false;
      }
      break; // a client may ignore it (we keep no tokens)
    case frame_type::stream:
      ok = on_stream(f);
      break;
    case frame_type::reset_stream:
      ok = on_reset_stream(f);
      break;
    case frame_type::stop_sending:
      ok = on_stop_sending(f);
      break;
    case frame_type::max_data:
      if (f.value > tx_max_data_) {
        tx_max_data_ = f.value;
        for (auto& s : mem_.streams)
          if (s.used && s.was_blocked)
            s.ev_writable = true;
      }
      break;
    case frame_type::max_stream_data:
      ok = on_max_stream_data(f);
      break;
    case frame_type::max_streams_bidi:
    case frame_type::max_streams_uni:
      ok = on_max_streams(f);
      break;
    case frame_type::data_blocked:
      max_data_pending_ = true; // tell it the current limit again
      break;
    case frame_type::stream_data_blocked:
      ok = on_stream_data_blocked(f);
      break;
    case frame_type::streams_blocked_bidi:
    case frame_type::streams_blocked_uni:
      break;
    case frame_type::new_connection_id:
      ok = on_new_connection_id(f);
      break;
    case frame_type::retire_connection_id:
      ok = on_retire_connection_id(f, dcid);
      break;
    case frame_type::path_challenge: {
      // The answer goes on the path the challenge came from (8.2.2).
      paths_[p].response = f.path_data;
      paths_[p].response_pending = true;
      break;
    }
    case frame_type::path_response:
      on_path_response(f, now_);
      break;
    case frame_type::connection_close:
    case frame_type::connection_close_app:
      on_close_frame(f, now_);
      return true;
    case frame_type::handshake_done:
      ok = on_handshake_done();
      break;
    }
    if (!ok)
      return false;
  }
  return true;
}

bool connection::on_crypto(level l, const frame& f) noexcept {
  auto& s = spaces_[lvl(l)];
  const auto r = s.crx.insert(f.offset, f.data);
  if (r == detail::recv_buffer::insert_result::beyond) {
    fail(transport_error::crypto_buffer_exceeded, static_cast<std::uint64_t>(f.type));
    return false;
  }
  if (r == detail::recv_buffer::insert_result::no_room) {
    ++stats_.range_overflows;
    dropped_fragment_ = true;
  }
  if (!deliver_crypto(l))
    return false;
  // RFC 9001 4.1.3: once TLS reads at a later level (its read keys are in), this level's
  // flow has ended; data past what TLS consumed (with a gap, which TLS never sees) is a
  // PROTOCOL_VIOLATION, not bytes to keep until the level goes (review P11T-10).
  if (l != level::application && spaces_[lvl(l) + 1].read.valid() && s.crx.highest > s.crx.read) {
    fail(transport_error::protocol_violation, static_cast<std::uint64_t>(f.type));
    return false;
  }
  return true;
}

bool connection::deliver_crypto(level l) noexcept {
  auto& s = spaces_[lvl(l)];
  while (s.crx.contiguous() > 0) {
    const auto piece = s.crx.peek();
    const auto st = tls_->provide(l, piece, sink_);
    s.crx.skip(piece.size());
    if (!st) {
      fail(st.error());
      return false;
    }
  }
  return after_tls();
}

bool connection::after_tls() noexcept {
  if (!peer_tp_applied_ && !tls_->peer_transport_parameters().empty())
    if (!apply_peer_parameters())
      return false;
  if (!complete_ && tls_->complete()) {
    if (!peer_tp_applied_) {
      fail(crypto_alert(alert_missing_extension)); // RFC 9001 8.2
      return false;
    }
    if (!spaces_[lvl(level::application)].read.valid() ||
        !spaces_[lvl(level::application)].write.valid()) {
      // A session that completes without the 1-RTT secrets is broken; nothing could be
      // sent once the Handshake keys go (review P11Q-3).
      fail(crypto_alert(alert_internal_error));
      return false;
    }
    complete_ = true;
    handshake_deadline_ = instant::max();
    state_ = conn_state::established;
    connected_event_ = true;
    if (role_ == role::server) {
      // The server's handshake is confirmed when it completes (RFC 9001 4.1.2).
      confirmed_ = true;
      handshake_done_pending_ = true;
      discard(level::handshake);
    }
    // Give the peer spare connection IDs (5.1.1).
    while (issue_cid()) {
    }
  }
  return true;
}

bool connection::apply_peer_parameters() noexcept {
  const role peer = role_ == role::client ? role::server : role::client;
  if (decode_transport_parameters(tls_->peer_transport_parameters(), peer, peer_tp_) !=
      transport_error::no_error) {
    fail(transport_error::transport_parameter_error);
    return false;
  }
  // 7.3: the parameters must repeat the connection IDs of the handshake.
  bool ok = peer_tp_.has_initial_scid && peer_tp_.initial_scid == peer_initial_scid_;
  if (role_ == role::client) {
    ok = ok && peer_tp_.has_original_dcid && peer_tp_.original_dcid == odcid_;
    ok = ok && (retried_ ? peer_tp_.has_retry_scid && peer_tp_.retry_scid == retry_scid_
                         : !peer_tp_.has_retry_scid);
  }
  if (!ok) {
    fail(transport_error::transport_parameter_error);
    return false;
  }
  peer_tp_applied_ = true;
  tx_max_data_ = peer_tp_.initial_max_data;
  peer_max_bidi_ = peer_tp_.initial_max_streams_bidi;
  peer_max_uni_ = peer_tp_.initial_max_streams_uni;
  if (peer_tp_.max_udp_payload_size < cfg_.max_datagram_size)
    cfg_.max_datagram_size = static_cast<std::size_t>(peer_tp_.max_udp_payload_size);
  if (role_ == role::client && peer_tp_.has_reset_token) {
    peer_cids_[0].has_token = true;
    peer_cids_[0].token = peer_tp_.reset_token;
  }
  restart_idle(now_);
  return true;
}

bool connection::on_handshake_done() noexcept {
  if (role_ == role::server) {
    fail(transport_error::protocol_violation,
         static_cast<std::uint64_t>(frame_type::handshake_done));
    return false;
  }
  if (!confirmed_) {
    confirmed_ = true;
    discard(level::handshake);
  }
  return true;
}

void connection::on_close_frame(const frame& f, instant now) noexcept {
  close_ = close_info{};
  close_.local = false;
  close_.app = f.type == frame_type::connection_close_app;
  close_.code = f.error_code;
  close_.frame = f.frame_kind;
  enter_draining(now);
}

// ---------------------------------------------------------------------------------------
// Connection IDs and paths

bool connection::issue_cid() noexcept {
  if (cfg_.local_cid_length == 0 || state_ == conn_state::closing ||
      state_ == conn_state::draining || state_ == conn_state::closed)
    return false;
  std::size_t live = 0;
  for (const auto& c : local_cids_)
    live += c.live;
  const std::uint64_t limit =
      std::min<std::uint64_t>(peer_tp_.active_connection_id_limit, max_local_cids);
  if (live >= limit)
    return false;
  if (cids_issued_ >= cfg_.cid_budget) {
    ++stats_.cid_budget_exhausted;
    return false;
  }
  for (auto& c : local_cids_) {
    if (c.live)
      continue;
    if (!make_cid(c.cid))
      return false;
    c.live = true;
    c.announce = true;
    c.seq = next_local_seq_++;
    reset_token(c.cid.bytes(), c.token);
    ++cids_issued_;
    ++stats_.cids_issued;
    return true;
  }
  return false;
}

bool connection::on_new_connection_id(const frame& f) noexcept {
  constexpr auto ft = static_cast<std::uint64_t>(frame_type::new_connection_id);
  // A peer that uses zero-length IDs cannot issue more (19.15).
  if (peer_initial_scid_.empty()) {
    fail(transport_error::protocol_violation, ft);
    return false;
  }
  for (const auto& c : peer_cids_) {
    if (!c.live)
      continue;
    const bool same_seq = c.seq == f.sequence;
    const bool same_cid = c.cid == f.cid;
    if (same_seq && same_cid && (!c.has_token || c.token == f.reset_token))
      return true; // a repeat
    if (same_seq || same_cid) {
      fail(transport_error::protocol_violation, ft);
      return false;
    }
  }
  auto queue_retire = [&](std::uint64_t seq) -> bool {
    if (!track_retire(seq)) {
      // More retirements unacknowledged than we track (5.1.2 allows the error).
      fail(transport_error::connection_id_limit_error, ft);
      return false;
    }
    return true;
  };
  // Already retired, by an earlier Retire Prior To or by us: retired again, not used
  // (19.15; review P11Q-20).
  if (f.sequence < peer_retire_prior_to_ || peer_retired_.contains(f.sequence))
    return queue_retire(f.sequence);
  if (f.retire_prior_to > peer_retire_prior_to_) {
    peer_retire_prior_to_ = f.retire_prior_to;
    peer_retired_.remove_below(peer_retire_prior_to_);
    for (auto& c : peer_cids_) {
      if (c.live && c.seq < peer_retire_prior_to_) {
        c.live = false;
        if (!queue_retire(c.seq))
          return false;
      }
    }
  }
  std::size_t live = 0, slot = peer_cids_.size();
  for (std::size_t i = 0; i < peer_cids_.size(); ++i) {
    if (peer_cids_[i].live)
      ++live;
    else if (slot == peer_cids_.size())
      slot = i;
  }
  if (live >= cfg_.active_connection_id_limit || slot == peer_cids_.size()) {
    fail(transport_error::connection_id_limit_error, ft);
    return false;
  }
  auto& c = peer_cids_[slot];
  c = peer_cid{};
  c.live = true;
  c.seq = f.sequence;
  c.cid = f.cid;
  c.has_token = true;
  c.token = f.reset_token;
  // A path whose ID was retired moves to a live one.
  for (auto& pa : paths_) {
    if (!pa.live || peer_cids_[pa.peer_cid].live)
      continue;
    for (std::size_t i = 0; i < peer_cids_.size(); ++i) {
      if (peer_cids_[i].live && !peer_cids_[i].used) {
        pa.peer_cid = i;
        peer_cids_[i].used = true;
        break;
      }
    }
  }
  return true;
}

bool connection::track_retire(std::uint64_t seq) noexcept {
  for (std::size_t i = 0; i < retire_count_; ++i)
    if (retires_[i].seq == seq) {
      retires_[i].queued = true;
      return true;
    }
  if (retire_count_ == retires_.size())
    return false;
  retires_[retire_count_++] = retirement{seq, true};
  return true;
}

bool connection::retire_owed() const noexcept {
  for (std::size_t i = 0; i < retire_count_; ++i)
    if (retires_[i].queued)
      return true;
  return false;
}

void connection::on_retire_acked(std::uint64_t seq) noexcept {
  for (std::size_t i = 0; i < retire_count_; ++i) {
    if (retires_[i].seq != seq)
      continue;
    for (std::size_t j = i + 1; j < retire_count_; ++j)
      retires_[j - 1] = retires_[j];
    --retire_count_;
    return;
  }
}

void connection::on_retire_lost(std::uint64_t seq) noexcept {
  // Sent again while unacknowledged; an entry already gone was acknowledged in another
  // packet. Never a new entry, so a loss cannot overflow the table (review P11Q-34).
  for (std::size_t i = 0; i < retire_count_; ++i)
    if (retires_[i].seq == seq)
      retires_[i].queued = true;
}

bool connection::retire_peer_cid(std::size_t i) noexcept {
  auto& c = peer_cids_[i];
  if (!c.live)
    return true;
  if (!track_retire(c.seq))
    return false;
  c.live = false;
  if (c.seq >= peer_retire_prior_to_)
    peer_retired_.add_merge(c.seq, c.seq + 1);
  return true;
}

bool connection::on_retire_connection_id(const frame& f, std::span<const std::byte> dcid) noexcept {
  constexpr auto ft = static_cast<std::uint64_t>(frame_type::retire_connection_id);
  // 19.16: a sequence number we never sent, or the ID this packet came to, is an error;
  // so is any retirement when we use zero-length IDs.
  if (cfg_.local_cid_length == 0 || f.sequence >= next_local_seq_) {
    fail(transport_error::protocol_violation, ft);
    return false;
  }
  for (auto& c : local_cids_) {
    if (!c.live || c.seq != f.sequence)
      continue;
    if (c.cid == dcid) {
      fail(transport_error::protocol_violation, ft);
      return false;
    }
    c.live = false;
    c.announce = false;
    (void)issue_cid();
    return true;
  }
  return true; // already retired
}

void connection::start_validation(std::size_t p, instant now) noexcept {
  auto& pa = paths_[p];
  pa.verified = false;
  if (!cfg_.entropy.fill(pa.challenge)) {
    ++stats_.path_failures;
    return;
  }
  pa.challenge_pending = true;
  pa.challenge_outstanding = true;
  pa.challenges_sent = 0;
  // 8.2.4: three times the larger of the PTO and the PTO with the initial RTT.
  const duration fresh = initial_rtt + std::max(initial_rtt * 2, granularity);
  pa.challenge_deadline = now + std::max(pto(), fresh) * 3;
  pa.challenge_next = now + pto();
}

void connection::on_path_response(const frame& f, instant now) noexcept {
  for (std::size_t i = 0; i < paths_.size(); ++i) {
    auto& pa = paths_[i];
    if (!pa.live || !pa.challenge_outstanding || pa.challenge != f.path_data)
      continue;
    pa.challenge_outstanding = false;
    pa.challenge_pending = false;
    pa.verified = true;
    pa.validated = true;
    pa.challenge_deadline = instant::max();
    ++stats_.paths_validated;
    if (migrating_ && i != active_) {
      // The client's new path works: move to it (9.2) and retire the old ID.
      const std::size_t old = active_;
      active_ = i;
      migrating_ = false;
      ++stats_.migrations;
      migrated_event_ = true;
      if (paths_[old].peer_cid != pa.peer_cid)
        (void)retire_peer_cid(paths_[old].peer_cid); // kept live if nothing can track it
      paths_[old].live = false;
      cc_.reset(cfg_.max_datagram_size);
      rtt_.reset();
    }
    (void)now;
  }
}

void connection::maybe_migrate(std::size_t p, std::uint64_t pn, std::span<const std::byte> dcid,
                               instant now) noexcept {
  if (has_nonprobing_ && pn < largest_nonprobing_)
    return; // only the highest-numbered non-probing packet moves us (9.3)
  has_nonprobing_ = true;
  largest_nonprobing_ = pn;
  if (p == active_ || role_ == role::client)
    return;
  const std::size_t old = active_;
  const bool same_host = paths_[old].addr.same_host(paths_[p].addr);
  active_ = p;
  ++stats_.migrations;
  migrated_event_ = true;
  // The path's connection ID was chosen when it appeared (choose_path_cid, 9.5).
  (void)dcid;
  if (!paths_[p].verified) {
    if (!same_host) {
      // 9.4: a new host resets congestion control and the RTT estimate.
      cc_.reset(cfg_.max_datagram_size);
      rtt_.reset();
    }
    start_validation(p, now);
  }
}

std::size_t connection::choose_path_cid(std::size_t p, std::span<const std::byte> dcid) noexcept {
  // 9.5: never one ID to two peer addresses, except that a peer whose packets keep their
  // DCID did not move on purpose (a NAT rebinding): it MAY keep the current one.
  if (paths_[active_].dcid == dcid) {
    ++stats_.cid_reused;
    return peer_cids_.size();
  }
  for (std::size_t i = 0; i < peer_cids_.size(); ++i) {
    if (peer_cids_[i].live && !peer_cids_[i].used) {
      paths_[p].peer_cid = i;
      peer_cids_[i].used = true;
      return i;
    }
  }
  return peer_cids_.size() + 1;
}

bool connection::migrate(std::uint8_t local) noexcept {
  if (role_ != role::client || !confirmed_ || peer_tp_.disable_active_migration || migrating_ ||
      state_ != conn_state::established)
    return false;
  std::size_t fresh = peer_cids_.size();
  for (std::size_t i = 0; i < peer_cids_.size(); ++i)
    if (peer_cids_[i].live && !peer_cids_[i].used) {
      fresh = i;
      break;
    }
  if (fresh == peer_cids_.size())
    return false; // 9.5: a new local address needs a new connection ID
  const std::size_t p = add_path(paths_[active_].addr, local);
  paths_[p].peer_cid = fresh;
  peer_cids_[fresh].used = true;
  paths_[p].validated = true; // the server's address is not in question
  migrating_ = true;
  start_validation(p, now_);
  return true;
}

// ---------------------------------------------------------------------------------------
// Streams (received frames)

detail::stream_slot* connection::find_stream(stream_id id) noexcept {
  for (auto& s : mem_.streams)
    if (s.used && s.id == id)
      return &s;
  return nullptr;
}

const detail::stream_slot* connection::find_stream(stream_id id) const noexcept {
  for (const auto& s : mem_.streams)
    if (s.used && s.id == id)
      return &s;
  return nullptr;
}

std::size_t connection::free_slots() const noexcept {
  std::size_t n = 0;
  for (const auto& s : mem_.streams)
    n += !s.used;
  return n;
}

detail::stream_slot* connection::new_slot(stream_id id) noexcept {
  for (auto& s : mem_.streams) {
    if (s.used)
      continue;
    std::byte* t = s.tx.mem;
    std::byte* r = s.rx.mem;
    const std::uint32_t tc = s.tx.cap, rc = s.rx.cap;
    s = detail::stream_slot{};
    s.tx.reset(t, tc);
    s.rx.reset(r, rc);
    s.used = true;
    s.id = id;
    s.tx.base = s.tx.end = s.tx.next = 0;
    s.rx_limit = rc;
    return &s;
  }
  return nullptr;
}

detail::stream_slot* connection::peer_stream(stream_id id, transport_error& err) noexcept {
  err = transport_error::no_error;
  const bool uni = is_uni(id);
  const std::uint64_t index = stream_index(id);
  if (is_local(id, role_)) {
    const std::uint64_t opened = uni ? next_local_uni_ : next_local_bidi_;
    if (index >= opened) {
      err = transport_error::stream_state_error; // a stream we have not opened (19.8)
      return nullptr;
    }
    return find_stream(id);
  }
  std::uint64_t& next = uni ? next_peer_uni_ : next_peer_bidi_;
  const std::uint64_t limit = uni ? local_max_uni_ : local_max_bidi_;
  if (index >= limit) {
    err = transport_error::stream_limit_error; // 4.6
    return nullptr;
  }
  if (index < next)
    return find_stream(id); // null: closed, the frame is ignored
  // Opening a stream opens the lower ones of its type (3.2).
  detail::stream_slot* s = nullptr;
  while (next <= index) {
    const stream_id nid = (next << 2) | (id & 3);
    s = new_slot(nid);
    if (!s) {
      err = transport_error::internal_error; // cannot happen: the limit counts slots
      return nullptr;
    }
    s->rx_state = detail::recv_state::recv;
    s->tx_state = uni ? detail::send_state::none : detail::send_state::ready;
    s->tx_limit = uni ? 0 : peer_tp_.initial_max_stream_data_bidi_local;
    s->ev_opened = true;
    ++next;
  }
  return s;
}

bool connection::on_stream(const frame& f) noexcept {
  const std::uint64_t ft = f.wire_type; // 0x08 to 0x0f, as sent
  if (is_uni(f.stream) && is_local(f.stream, role_)) {
    fail(transport_error::stream_state_error, ft); // our send-only stream (19.8)
    return false;
  }
  transport_error err;
  auto* s = peer_stream(f.stream, err);
  if (err != transport_error::no_error) {
    fail(err, ft);
    return false;
  }
  if (!s || s->rx_state == detail::recv_state::reset_recvd ||
      s->rx_state == detail::recv_state::reset_read || s->rx_state == detail::recv_state::data_read)
    return true;
  const std::uint64_t end = f.offset + f.data.size();
  const bool known = s->rx_state == detail::recv_state::size_known ||
                     s->rx_state == detail::recv_state::data_recvd;
  // Final size (4.5).
  if ((known && (end > s->final_size || (f.fin && end != s->final_size))) ||
      (f.fin && !known && end < s->rx.highest)) {
    fail(transport_error::final_size_error, ft);
    return false;
  }
  // Flow control (4.1).
  if (end > s->rx_limit) {
    fail(transport_error::flow_control_error, ft);
    return false;
  }
  if (end > s->rx.highest) {
    rx_data_ += end - s->rx.highest;
    if (rx_data_ > rx_max_data_) {
      fail(transport_error::flow_control_error, ft);
      return false;
    }
  }
  if (f.fin && !known) {
    s->final_size = end;
    s->rx_state = detail::recv_state::size_known;
  }
  const auto r = s->rx.insert(f.offset, f.data);
  if (r == detail::recv_buffer::insert_result::no_room) {
    ++stats_.range_overflows;
    dropped_fragment_ = true;
  }
  if (s->rx_state == detail::recv_state::size_known &&
      s->rx.read + s->rx.contiguous() == s->final_size)
    s->rx_state = detail::recv_state::data_recvd;
  if (s->rx.contiguous() > 0 || s->rx_state == detail::recv_state::data_recvd)
    s->ev_readable = true;
  return true;
}

bool connection::on_reset_stream(const frame& f) noexcept {
  constexpr auto ft = static_cast<std::uint64_t>(frame_type::reset_stream);
  if (is_uni(f.stream) && is_local(f.stream, role_)) {
    fail(transport_error::stream_state_error, ft);
    return false;
  }
  transport_error err;
  auto* s = peer_stream(f.stream, err);
  if (err != transport_error::no_error) {
    fail(err, ft);
    return false;
  }
  if (!s || s->rx_state == detail::recv_state::reset_recvd ||
      s->rx_state == detail::recv_state::reset_read || s->rx_state == detail::recv_state::data_read)
    return true;
  const bool known = s->rx_state == detail::recv_state::size_known ||
                     s->rx_state == detail::recv_state::data_recvd;
  if ((known && f.value != s->final_size) || f.value < s->rx.highest) {
    fail(transport_error::final_size_error, ft);
    return false;
  }
  if (f.value > s->rx_limit) {
    fail(transport_error::flow_control_error, ft);
    return false;
  }
  if (f.value > s->rx.highest) {
    rx_data_ += f.value - s->rx.highest;
    if (rx_data_ > rx_max_data_) {
      fail(transport_error::flow_control_error, ft);
      return false;
    }
    s->rx.highest = f.value;
  }
  // The unread bytes give their connection credit back (4.5).
  rx_consumed_ += f.value - s->rx.read;
  s->rx.read = f.value;
  s->rx.have.clear();
  s->final_size = f.value;
  s->rx_state = detail::recv_state::reset_recvd;
  s->peer_code = f.error_code;
  s->ev_reset = true;
  s->ev_readable = false;
  s->stop_pending = false;
  if (rx_consumed_ + cfg_.max_data - rx_max_data_ >= cfg_.max_data / 2) {
    rx_max_data_ = rx_consumed_ + cfg_.max_data;
    max_data_pending_ = true;
  }
  return true;
}

bool connection::on_stop_sending(const frame& f) noexcept {
  constexpr auto ft = static_cast<std::uint64_t>(frame_type::stop_sending);
  if (is_uni(f.stream) && !is_local(f.stream, role_)) {
    fail(transport_error::stream_state_error, ft); // our receive-only stream (19.5)
    return false;
  }
  transport_error err;
  auto* s = peer_stream(f.stream, err);
  if (err != transport_error::no_error) {
    fail(err, ft);
    return false;
  }
  if (!s)
    return true;
  s->peer_code = f.error_code;
  s->ev_stop = true;
  // 3.5: answer with RESET_STREAM, with the code it gave.
  if (s->tx_state == detail::send_state::ready || s->tx_state == detail::send_state::send ||
      s->tx_state == detail::send_state::data_sent)
    (void)reset_stream(s->id, f.error_code);
  return true;
}

bool connection::on_max_stream_data(const frame& f) noexcept {
  constexpr auto ft = static_cast<std::uint64_t>(frame_type::max_stream_data);
  if (is_uni(f.stream) && !is_local(f.stream, role_)) {
    fail(transport_error::stream_state_error, ft);
    return false;
  }
  transport_error err;
  auto* s = peer_stream(f.stream, err);
  if (err != transport_error::no_error) {
    fail(err, ft);
    return false;
  }
  if (s && f.value > s->tx_limit) {
    s->tx_limit = f.value;
    if (s->was_blocked)
      s->ev_writable = true;
  }
  return true;
}

bool connection::on_stream_data_blocked(const frame& f) noexcept {
  constexpr auto ft = static_cast<std::uint64_t>(frame_type::stream_data_blocked);
  if (is_uni(f.stream) && is_local(f.stream, role_)) {
    fail(transport_error::stream_state_error, ft);
    return false;
  }
  transport_error err;
  auto* s = peer_stream(f.stream, err);
  if (err != transport_error::no_error) {
    fail(err, ft);
    return false;
  }
  if (s && s->rx_state == detail::recv_state::recv)
    s->max_data_pending = true;
  return true;
}

bool connection::on_max_streams(const frame& f) noexcept {
  std::uint64_t& m = f.type == frame_type::max_streams_bidi ? peer_max_bidi_ : peer_max_uni_;
  if (f.value > m)
    m = f.value;
  return true;
}

// ---------------------------------------------------------------------------------------
// Streams (the application's side)

std::expected<stream_id, stream_error> connection::open_stream(stream_kind k) noexcept {
  if (state_ == conn_state::closing || state_ == conn_state::draining ||
      state_ == conn_state::closed)
    return std::unexpected(stream_error::connection_closed);
  if (!complete_)
    return std::unexpected(stream_error::not_ready);
  const bool uni = k == stream_kind::uni;
  std::uint64_t& count = uni ? next_local_uni_ : next_local_bidi_;
  const std::uint64_t limit = uni ? peer_max_uni_ : peer_max_bidi_;
  if (count >= limit) {
    // STREAMS_BLOCKED once per limit (19.14), however often the application asks.
    std::uint64_t& at = uni ? streams_blocked_uni_at_ : streams_blocked_bidi_at_;
    if (at != limit) {
      at = limit;
      (uni ? streams_blocked_uni_pending_ : streams_blocked_bidi_pending_) = true;
    }
    return std::unexpected(stream_error::limit);
  }
  // Slots the peer may still claim stay free.
  const std::uint64_t peer_open_bidi = next_peer_bidi_ - peer_closed_bidi_;
  const std::uint64_t peer_open_uni = next_peer_uni_ - peer_closed_uni_;
  const std::uint64_t reserved =
      (cfg_.max_streams_bidi > peer_open_bidi ? cfg_.max_streams_bidi - peer_open_bidi : 0) +
      (cfg_.max_streams_uni > peer_open_uni ? cfg_.max_streams_uni - peer_open_uni : 0);
  if (free_slots() <= reserved)
    return std::unexpected(stream_error::limit);
  const stream_id id = first_stream(role_, k) + 4 * count;
  auto* s = new_slot(id);
  if (!s)
    return std::unexpected(stream_error::limit);
  ++count;
  s->tx_state = detail::send_state::ready;
  s->rx_state = uni ? detail::recv_state::none : detail::recv_state::recv;
  s->tx_limit =
      uni ? peer_tp_.initial_max_stream_data_uni : peer_tp_.initial_max_stream_data_bidi_remote;
  return id;
}

std::size_t connection::writable(stream_id id) const noexcept {
  const auto* s = find_stream(id);
  if (!s || s->fin ||
      (s->tx_state != detail::send_state::ready && s->tx_state != detail::send_state::send))
    return 0;
  return s->tx.room();
}

std::expected<std::size_t, stream_error>
connection::write(stream_id id, std::span<const std::byte> data, io::write_option opt) noexcept {
  if (state_ == conn_state::closing || state_ == conn_state::draining ||
      state_ == conn_state::closed)
    return std::unexpected(stream_error::connection_closed);
  auto* s = find_stream(id);
  if (!s)
    return std::unexpected(stream_error::unknown_stream);
  if (s->tx_state == detail::send_state::none)
    return std::unexpected(stream_error::wrong_direction);
  if (s->tx_state == detail::send_state::reset_sent ||
      s->tx_state == detail::send_state::reset_recvd)
    return std::unexpected(stream_error::reset);
  if (s->fin)
    return std::unexpected(stream_error::finished);
  const std::size_t n = s->tx.write(data);
  if (n < data.size())
    s->was_blocked = true;
  s->tx_state = detail::send_state::send;
  if (opt != io::write_option::none)
    s->flush = true;
  if (opt == io::write_option::flush_and_shutdown_write && n == data.size()) {
    s->fin = true;
    s->fin_at = s->tx.end;
    s->fin_pending = true;
  }
  return n;
}

void connection::on_app_read(detail::stream_slot& s, std::size_t n) noexcept {
  rx_consumed_ += n;
  const std::uint64_t window = s.rx.cap;
  const std::uint64_t limit = s.rx.read + window;
  if (s.rx_state == detail::recv_state::recv && limit - s.rx_limit >= window / 2) {
    s.rx_limit = limit;
    s.max_data_pending = true;
  }
  if (rx_consumed_ + cfg_.max_data - rx_max_data_ >= cfg_.max_data / 2) {
    rx_max_data_ = rx_consumed_ + cfg_.max_data;
    max_data_pending_ = true;
  }
}

std::expected<std::size_t, stream_error> connection::read(stream_id id, std::span<std::byte> out,
                                                          bool& fin) noexcept {
  fin = false;
  auto* s = find_stream(id);
  if (!s)
    return std::unexpected(stream_error::unknown_stream);
  if (s->rx_state == detail::recv_state::none)
    return std::unexpected(stream_error::wrong_direction);
  if (s->rx_state == detail::recv_state::reset_recvd ||
      s->rx_state == detail::recv_state::reset_read) {
    s->rx_state = detail::recv_state::reset_read;
    maybe_free(*s);
    return std::unexpected(stream_error::reset);
  }
  const std::size_t n = s->rx.consume(out);
  if (n)
    on_app_read(*s, n);
  if (s->rx_state == detail::recv_state::data_recvd && s->rx.read == s->final_size) {
    s->rx_state = detail::recv_state::data_read;
    fin = true;
    maybe_free(*s);
  } else if (s->rx_state == detail::recv_state::data_read) {
    fin = true;
  }
  return n;
}

std::expected<void, stream_error> connection::reset_stream(stream_id id,
                                                           std::uint64_t code) noexcept {
  auto* s = find_stream(id);
  if (!s)
    return std::unexpected(stream_error::unknown_stream);
  if (s->tx_state == detail::send_state::none)
    return std::unexpected(stream_error::wrong_direction);
  if (s->tx_state == detail::send_state::data_recvd ||
      s->tx_state == detail::send_state::reset_sent ||
      s->tx_state == detail::send_state::reset_recvd)
    return {};
  s->tx_state = detail::send_state::reset_sent;
  s->reset_code = code;
  s->reset_pending = true;
  s->fin_pending = false;
  s->tx.lost.clear();
  s->blocked_pending = false;
  return {};
}

std::expected<void, stream_error> connection::stop_sending(stream_id id,
                                                           std::uint64_t code) noexcept {
  auto* s = find_stream(id);
  if (!s)
    return std::unexpected(stream_error::unknown_stream);
  if (s->rx_state == detail::recv_state::none)
    return std::unexpected(stream_error::wrong_direction);
  if (s->rx_state == detail::recv_state::recv || s->rx_state == detail::recv_state::size_known) {
    s->stop_code = code;
    s->stop_pending = true;
  }
  return {};
}

void connection::maybe_free(detail::stream_slot& s) noexcept {
  using detail::recv_state;
  using detail::send_state;
  const bool tx_done = s.tx_state == send_state::none || s.tx_state == send_state::data_recvd ||
                       s.tx_state == send_state::reset_recvd;
  const bool rx_done = s.rx_state == recv_state::none || s.rx_state == recv_state::data_read ||
                       s.rx_state == recv_state::reset_read;
  if (!tx_done || !rx_done || s.reset_pending || s.stop_pending)
    return;
  if (!is_local(s.id, role_)) {
    // The peer may open another (4.6).
    if (is_uni(s.id)) {
      ++peer_closed_uni_;
      local_max_uni_ = peer_closed_uni_ + cfg_.max_streams_uni;
      max_streams_uni_pending_ = true;
    } else {
      ++peer_closed_bidi_;
      local_max_bidi_ = peer_closed_bidi_ + cfg_.max_streams_bidi;
      max_streams_bidi_pending_ = true;
    }
  }
  s.used = false;
}

bool connection::poll_event(event& e) noexcept {
  e = event{};
  if (connected_event_) {
    connected_event_ = false;
    e.kind = event_kind::connected;
    return true;
  }
  for (auto& s : mem_.streams) {
    if (!s.used)
      continue;
    e.stream = s.id;
    if (s.ev_opened) {
      s.ev_opened = false;
      e.kind = event_kind::stream_opened;
      return true;
    }
    if (s.ev_reset) {
      s.ev_reset = false;
      e.kind = event_kind::stream_reset;
      e.code = s.peer_code;
      return true;
    }
    if (s.ev_stop) {
      s.ev_stop = false;
      e.kind = event_kind::stop_sending;
      e.code = s.peer_code;
      return true;
    }
    if (s.ev_readable) {
      s.ev_readable = false;
      e.kind = event_kind::readable;
      return true;
    }
    if (s.ev_writable) {
      s.ev_writable = false;
      s.was_blocked = false;
      e.kind = event_kind::writable;
      return true;
    }
  }
  e.stream = 0;
  if (migrated_event_) {
    migrated_event_ = false;
    e.kind = event_kind::migrated;
    return true;
  }
  if (closed_event_) {
    closed_event_ = false;
    e.kind = event_kind::closed;
    e.code = close_.code;
    return true;
  }
  return false;
}

// ---------------------------------------------------------------------------------------
// Closing and timers

void connection::fail(transport_error e, std::uint64_t frame_type) noexcept {
  if (state_ == conn_state::closing || state_ == conn_state::draining ||
      state_ == conn_state::closed || state_ == conn_state::idle)
    return;
  close_ = close_info{};
  close_.code = static_cast<std::uint64_t>(e);
  close_.frame = frame_type;
  state_ = conn_state::closing;
  close_pending_ = true;
  closed_event_ = true;
  close_deadline_ = now_ + pto() * 3;
}

void connection::close(std::uint64_t app_code, std::span<const std::byte> reason) noexcept {
  if (state_ == conn_state::closing || state_ == conn_state::draining ||
      state_ == conn_state::closed || state_ == conn_state::idle)
    return;
  close_ = close_info{};
  close_.app = true;
  close_.code = app_code;
  close_reason_len_ = std::min(reason.size(), close_reason_.size());
  std::copy_n(reason.begin(), close_reason_len_, close_reason_.begin());
  state_ = conn_state::closing;
  close_pending_ = true;
  closed_event_ = true;
  close_deadline_ = now_ + pto() * 3;
}

void connection::enter_draining(instant now) noexcept {
  state_ = conn_state::draining;
  close_pending_ = false;
  closed_event_ = true;
  close_deadline_ = now + pto() * 3;
}

void connection::finish() noexcept {
  state_ = conn_state::closed;
  for (auto& s : spaces_) {
    s.read.clear();
    s.write.clear();
  }
  prev_read_.clear();
  next_read_.clear();
}

duration connection::idle_period() const noexcept {
  duration d = cfg_.idle_timeout;
  if (peer_tp_applied_ && peer_tp_.max_idle_timeout_ms) {
    const duration p = time::milliseconds(static_cast<std::int64_t>(
        std::min<std::uint64_t>(peer_tp_.max_idle_timeout_ms, std::uint64_t{1} << 40)));
    if (d == duration::zero() || p < d)
      d = p;
  }
  if (d == duration::zero())
    return duration::max();
  const duration floor = pto() * 3;
  return d > floor ? d : floor;
}

void connection::restart_idle(instant now) noexcept { idle_deadline_ = now + idle_period(); }

std::uint64_t connection::confidentiality_limit() const noexcept {
  if (cfg_.confidentiality_limit)
    return cfg_.confidentiality_limit;
  return limits_of(spaces_[2].write.suite()).confidentiality;
}

std::uint64_t connection::integrity_limit() const noexcept {
  if (cfg_.integrity_limit)
    return cfg_.integrity_limit;
  return limits_of(spaces_[2].read.valid() ? spaces_[2].read.suite() : spaces_[1].read.suite())
      .integrity;
}

instant connection::next_timeout() const noexcept {
  if (state_ == conn_state::idle || state_ == conn_state::closed)
    return instant::max();
  if (state_ == conn_state::closing || state_ == conn_state::draining)
    return close_deadline_;
  instant t = std::min({idle_deadline_, loss_timer_, handshake_deadline_});
  for (const auto& s : spaces_)
    if (!s.discarded && !s.ack_pending && s.ack_deadline < t)
      t = s.ack_deadline;
  for (const auto& p : paths_) {
    if (!p.live || !p.challenge_outstanding)
      continue;
    t = std::min({t, p.challenge_deadline, p.challenge_next});
  }
  if (prev_read_.valid())
    t = std::min(t, prev_read_expiry_);
  return t;
}

void connection::on_timeout(instant now) noexcept {
  now_ = now;
  if (state_ == conn_state::idle || state_ == conn_state::closed)
    return;
  if (state_ == conn_state::closing || state_ == conn_state::draining) {
    if (now >= close_deadline_)
      finish();
    return;
  }
  if (now >= idle_deadline_) {
    close_ = close_info{};
    close_.idle = true;
    closed_event_ = true;
    finish(); // silently (10.1)
    return;
  }
  if (now >= handshake_deadline_) {
    // Silently too: the peer may be a spoofed address (review P11Q-2).
    close_ = close_info{};
    close_.handshake_timeout = true;
    closed_event_ = true;
    finish();
    return;
  }
  for (auto& s : spaces_) {
    if (!s.discarded && s.ack_deadline <= now) {
      s.ack_pending = true;
      s.ack_deadline = instant::max();
    }
  }
  for (std::size_t i = 0; i < paths_.size(); ++i) {
    auto& p = paths_[i];
    if (!p.live || !p.challenge_outstanding)
      continue;
    if (now >= p.challenge_deadline) {
      p.challenge_outstanding = false;
      p.challenge_pending = false;
      p.challenge_deadline = instant::max();
      ++stats_.path_failures;
      if (i == active_) {
        // 9.3.2: back to the last validated address, or end the connection silently.
        const std::size_t other = 1 - i;
        if (paths_[other].live && paths_[other].verified) {
          active_ = other;
          p.live = false;
          migrated_event_ = true;
        } else {
          close_ = close_info{};
          close_.code = static_cast<std::uint64_t>(transport_error::no_viable_path);
          closed_event_ = true;
          finish();
          return;
        }
      } else {
        p.live = false;
        migrating_ = false;
      }
    } else if (now >= p.challenge_next) {
      p.challenge_pending = true; // another PATH_CHALLENGE, once per PTO
      p.challenge_next = now + pto();
    }
  }
  if (prev_read_.valid() && now >= prev_read_expiry_) {
    prev_read_.clear();
    prev_read_expiry_ = instant::max();
  }
  if (now >= loss_timer_)
    on_loss_timer(now);
}

} // namespace vtr::quic
