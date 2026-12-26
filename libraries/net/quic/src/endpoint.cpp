// The server endpoint: routing, Version Negotiation, Retry and stateless resets.
#include <algorithm>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/quic/endpoint.hpp>

namespace vtr::quic {

namespace {

constexpr std::size_t mac_size = 16;

void address_bytes(crypto::hmac<crypto::sha256>& m, const path_address& a) noexcept {
  const std::byte meta[3] = {static_cast<std::byte>(a.host_len),
                             static_cast<std::byte>(a.port >> 8), static_cast<std::byte>(a.port)};
  m.update(meta);
  m.update(std::span(a.host.data(), a.host_len));
}

} // namespace

endpoint::endpoint(const endpoint_config& cfg, std::span<connection* const> slots,
                   std::span<closed_connection> closed) noexcept
    : cfg_(cfg), slots_(slots), closed_(closed) {}

void endpoint::limit_receive(std::size_t octets) noexcept {
  config& c = cfg_.connection;
  constexpr std::size_t largest = 65527; // RFC 9000 18.2's maximum
  const std::size_t configured = c.max_udp_payload_size != 0 ? c.max_udp_payload_size : largest;
  std::size_t limit = octets < configured ? octets : configured;
  if (limit < c.max_datagram_size)
    limit = c.max_datagram_size;
  c.max_udp_payload_size = limit;
}

closed_connection* endpoint::closed_for(std::span<const std::byte> dcid, instant now) noexcept {
  for (auto& k : closed_) {
    if (now >= k.until)
      continue;
    for (std::size_t i = 0; i < k.cid_count; ++i)
      if (k.cids[i] == dcid)
        return &k;
  }
  return nullptr;
}

std::size_t endpoint::answer_closed(closed_connection& k, std::size_t size,
                                    const path_address& from, std::span<std::byte> reply) noexcept {
  // 10.2.1: from an address the connection never validated, discarded.
  if (k.size == 0 || !(from == k.peer))
    return 0;
  k.received += size;
  // Like the connection's own closing state: an answer at the 1st, 2nd, 4th, ... datagram.
  if (++k.arrived < k.answered)
    return 0;
  k.answered = k.arrived * 2;
  // 10.2.1: without the keys, never more than three times what arrived.
  if (k.sent + k.size > 3 * k.received || reply.size() < k.size)
    return 0;
  std::copy_n(k.datagram.begin(), k.size, reply.begin());
  k.sent += k.size;
  ++stats_.closed_replies;
  return k.size;
}

std::size_t endpoint::retire_closing(instant now) noexcept {
  closed_connection* record = nullptr;
  for (auto& k : closed_)
    if (record == nullptr && now >= k.until)
      record = &k;
  std::size_t slot = slots_.size();
  for (std::size_t i = 0; i < slots_.size(); ++i) {
    const conn_state st = slots_[i]->state();
    if ((st == conn_state::closing || st == conn_state::draining) &&
        (slot == slots_.size() || slots_[i]->next_timeout() < slots_[slot]->next_timeout()))
      slot = i;
  }
  if (record == nullptr || slot == slots_.size())
    return slots_.size();
  connection& c = *slots_[slot];
  closed_connection& k = *record;
  k = closed_connection{};
  k.cid_count = static_cast<std::uint8_t>(c.routing_cids(k.cids));
  k.peer = c.peer_address();
  k.size = static_cast<std::uint16_t>(c.closing_datagram(k.datagram, now));
  k.until = c.next_timeout(); // after the send, which starts a closing period not yet begun
  ++stats_.retired;
  return slot;
}

std::size_t endpoint::make_token(const path_address& client, std::span<const std::byte> odcid,
                                 std::span<const std::byte> scid, instant now,
                                 std::span<std::byte> out) const noexcept {
  // time (8) | odcid length (1) | odcid | HMAC(key, "retry" | time | address | odcid | scid)
  const std::size_t n = 8 + 1 + odcid.size() + mac_size;
  if (odcid.size() > max_cid_length || out.size() < n)
    return 0;
  const auto t = static_cast<std::uint64_t>(now.ns);
  for (std::size_t i = 0; i < 8; ++i)
    out[i] = static_cast<std::byte>(t >> (56 - 8 * i));
  out[8] = static_cast<std::byte>(odcid.size());
  std::copy(odcid.begin(), odcid.end(), out.begin() + 9);
  crypto::hmac<crypto::sha256> m(cfg_.connection.static_key);
  constexpr char label[] = "vtr quic retry";
  m.update(std::span(reinterpret_cast<const std::byte*>(label), sizeof label - 1));
  m.update(out.first(9 + odcid.size()));
  address_bytes(m, client);
  m.update(scid);
  const auto d = m.finish();
  std::copy_n(d.begin(), mac_size, out.begin() + static_cast<std::ptrdiff_t>(9 + odcid.size()));
  return n;
}

bool endpoint::check_token(std::span<const std::byte> token, const path_address& client,
                           std::span<const std::byte> scid, instant now,
                           connection_id& odcid) const noexcept {
  if (token.size() < 9 + mac_size)
    return false;
  const std::size_t olen = static_cast<std::uint8_t>(token[8]);
  if (olen > max_cid_length || token.size() != 9 + olen + mac_size)
    return false;
  std::array<std::byte, 9 + max_cid_length + mac_size> expect{};
  if (make_token(client, token.subspan(9, olen), scid,
                 instant{static_cast<std::int64_t>(crypto::load_be64(token.data()))},
                 expect) != token.size())
    return false;
  if (!crypto::equal(std::span(expect.data(), token.size()), token))
    return false;
  const instant issued{static_cast<std::int64_t>(crypto::load_be64(token.data()))};
  if (issued > now || now - issued > cfg_.token_lifetime)
    return false;
  odcid = connection_id(token.subspan(9, olen));
  return true;
}

std::size_t endpoint::stateless_reset(std::span<const std::byte> d, std::span<const std::byte> dcid,
                                      instant now, std::span<std::byte> reply) noexcept {
  // 10.3.3: smaller than what caused it, and at least 21 bytes; rate limited.
  if (d.size() <= min_stateless_reset || reply.size() < min_stateless_reset) {
    ++stats_.resets_limited;
    return 0;
  }
  if (now - window_start_ >= cfg_.reset_window || now < window_start_) {
    window_start_ = now;
    window_resets_ = 0;
  }
  if (window_resets_ >= cfg_.resets_per_window) {
    ++stats_.resets_limited;
    return 0;
  }
  const std::size_t size = std::min({d.size() - 1, std::size_t{43}, reply.size()});
  std::array<std::byte, 64> random{};
  if (!cfg_.connection.entropy.fill(std::span(random.data(), size - reset_token_size)))
    return 0;
  std::array<std::byte, reset_token_size> token{};
  stateless_reset_token(cfg_.connection.static_key, dcid, token);
  const std::size_t n = write_stateless_reset(reply, size, token, random);
  if (n) {
    ++window_resets_;
    ++stats_.stateless_resets;
  }
  return n;
}

endpoint::outcome endpoint::receive(std::span<std::byte> d, const path_address& from, instant now,
                                    std::span<std::byte> reply) noexcept {
  outcome out;
  ++stats_.datagrams;
  header h;
  const auto st = parse_header(d, cfg_.connection.local_cid_length, h);
  if (st == header_status::malformed) {
    ++stats_.dropped;
    return out;
  }
  // Version Negotiation for a version we do not speak (6.1), only for datagrams a client's
  // Initial could be (at least 1200 bytes), so it cannot be used to amplify.
  if (h.type == packet_type::unknown_version) {
    if (d.size() < min_initial_datagram || reply.size() < min_initial_datagram) {
      ++stats_.dropped;
      return out;
    }
    std::byte r = std::byte{0};
    (void)cfg_.connection.entropy.fill(std::span(&r, 1));
    // Version 1 and a reserved version (0x?a?a?a?a, 6.3) so clients do not ossify.
    const std::uint32_t versions[] = {version_1, 0x1a2a3a4a};
    out.reply =
        write_version_negotiation(reply, h.dcid, h.scid, versions, static_cast<std::uint8_t>(r));
    if (out.reply)
      ++stats_.version_negotiations;
    return out;
  }
  if (h.type == packet_type::version_negotiation) {
    ++stats_.dropped;
    return out;
  }
  for (auto* c : slots_) {
    if (c->owns_cid(h.dcid)) {
      c->receive(d, from, 0, now);
      ++stats_.routed;
      out.conn = c;
      return out;
    }
  }
  if (closed_connection* k = closed_for(h.dcid, now)) {
    out.reply = answer_closed(*k, d.size(), from, reply);
    return out;
  }
  if (h.type == packet_type::one_rtt) {
    // 10.3.1: a datagram no connection ID routes may be the stateless reset of a client
    // that lost its state; the connection talking to that address checks its last bytes.
    for (auto* c : slots_) {
      const conn_state cs = c->state();
      if ((cs != conn_state::established && cs != conn_state::handshaking) ||
          !(c->peer_address() == from))
        continue;
      c->receive(d, from, 0, now);
      if (c->state() == conn_state::draining) {
        out.conn = c;
        return out;
      }
    }
    out.reply = stateless_reset(d, h.dcid, now, reply);
    return out;
  }
  if (h.type != packet_type::initial || st != header_status::ok) {
    ++stats_.dropped;
    return out;
  }
  if (d.size() < min_initial_datagram) {
    ++stats_.short_initials; // 14.1
    return out;
  }
  // 7.2: a client's first DCID has at least 8 unpredictable bytes (a Retry's SCID, which
  // a token answers, may be shorter).
  if (h.token.empty() && h.dcid.size() < min_initial_dcid) {
    ++stats_.short_initials;
    return out;
  }
  accept_info info;
  info.dcid = h.dcid;
  info.scid = h.scid;
  info.odcid = h.dcid;
  connection_id odcid;
  std::size_t free = 0;
  for (const connection* c : slots_)
    free += c->state() == conn_state::idle || c->state() == conn_state::closed;
  // Address validation first when asked to, and when the slots run short, so a spoofed
  // Initial cannot take one (8.1.2; review P11Q-2).
  if (cfg_.require_retry || !h.token.empty() || free <= cfg_.retry_reserve) {
    if (h.token.empty()) {
      if (reply.size() < min_initial_datagram)
        return out;
      connection_id scid;
      scid.resize(cfg_.connection.local_cid_length);
      std::array<std::byte, 9 + max_cid_length + mac_size> token{};
      std::byte r = std::byte{0};
      if (!cfg_.connection.entropy.fill(scid.data()) ||
          !cfg_.connection.entropy.fill(std::span(&r, 1)))
        return out;
      const std::size_t tl = make_token(from, h.dcid, scid.bytes(), now, token);
      out.reply = write_retry(reply, h.scid, scid.bytes(), h.dcid, std::span(token.data(), tl),
                              static_cast<std::uint8_t>(r));
      if (out.reply)
        ++stats_.retries;
      return out;
    }
    if (!check_token(h.token, from, h.dcid, now, odcid)) {
      ++stats_.invalid_tokens; // 8.1.3: dropped
      return out;
    }
    info.odcid = odcid.bytes();
    info.retried = true;
    info.address_validated = true;
  }
  std::size_t slot = slots_.size();
  for (std::size_t i = 0; i < slots_.size() && slot == slots_.size(); ++i)
    if (slots_[i]->state() == conn_state::idle || slots_[i]->state() == conn_state::closed)
      slot = i;
  // Next, the slot of a connection that has closed (its record answers for it), before
  // ending a live handshake.
  if (slot == slots_.size())
    slot = retire_closing(now);
  if (slot == slots_.size() && info.address_validated) {
    // A validated client takes the slot of a handshake whose address never was: the only
    // kind a spoofed Initial can make.
    for (std::size_t i = 0; i < slots_.size() && slot == slots_.size(); ++i)
      if (slots_[i]->state() == conn_state::handshaking && !slots_[i]->address_validated()) {
        slot = i;
        ++stats_.evicted;
      }
  }
  if (slot < slots_.size()) {
    const std::size_t i = slot;
    connection* c = slots_[i];
    if (c->state() != conn_state::idle)
      c->reset();
    tls_session* tls = cfg_.tls.make(cfg_.tls.ctx, i);
    if (!tls || !c->accept(cfg_.connection, *tls, info, from, now)) {
      c->reset();
      ++stats_.refused;
      out.reply = refusal(h, reply);
      return out;
    }
    c->receive(d, from, 0, now);
    ++stats_.accepted;
    out.conn = c;
    out.accepted = true;
    return out;
  }
  ++stats_.refused;
  out.reply = refusal(h, reply);
  return out;
}

std::size_t endpoint::refusal(const header& h, std::span<std::byte> reply) const noexcept {
  // 5.2.2: one Initial packet with CONNECTION_CLOSE (CONNECTION_REFUSED), under the
  // Initial keys of the client's DCID, so nothing is kept. Some 70 bytes answer an Initial
  // of at least 1200: well within three times what arrived (8.1). Not ack-eliciting, so
  // not padded (14.1).
  packet_key read, write;
  initial_keys(h.dcid, role::server, read, write, cfg_.connection.cpu);
  constexpr std::size_t pn_len = 1; // packet number 0; the frame leaves room for the sample
  writer w(reply);
  w.u8(static_cast<std::uint8_t>(0xc0 | (pn_len - 1))); // Initial (17.2.2)
  w.uint(version_1, 4);
  w.u8(static_cast<std::uint8_t>(h.scid.size()));
  w.bytes(h.scid);
  w.u8(static_cast<std::uint8_t>(h.dcid.size()));
  w.bytes(h.dcid);
  w.varint(0); // no token
  std::byte* length_at = w.reserve(2);
  const std::size_t pn_at = w.size();
  w.uint(0, pn_len);
  const std::size_t hdr = w.size();
  write_connection_close(w, false, static_cast<std::uint64_t>(transport_error::connection_refused),
                         0, {});
  const std::size_t body = w.size() - hdr;
  w.zeros(aead_tag_size);
  if (!w.ok() || length_at == nullptr)
    return 0;
  put_varint_at(length_at, pn_len + body + aead_tag_size, 2);
  const std::size_t total = hdr + body + aead_tag_size;
  if (!write.seal(0, reply.first(hdr), reply.subspan(hdr, body), reply.subspan(hdr, total - hdr)) ||
      !protect_header(write, reply.first(total), pn_at, pn_len))
    return 0;
  return total;
}

} // namespace vtr::quic
