// The handshake's edges (RFC 9000 6, 7, 10.3, 12.4, 17; RFC 9001 4, 5.7, 6; RFC 9002
// 6.2.2.1): when each level's keys go and what comes for a level after, packets a side
// may not process yet, late or malformed Version Negotiation and Retry, frames a level
// does not allow, a ClientHello that fails, key updates and their limits, stateless
// resets either way, and the client's anti-deadlock probe.
#include <vtr/quic/testing/harness.hpp>
#include <vtr/testing/testing.hpp>

#include "peer.hpp"

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;
using namespace quic_test;

namespace {

// The types of the packets in a datagram (short headers carry 8-byte IDs here).
std::vector<packet_type> types(std::span<const std::byte> d) {
  std::vector<packet_type> out;
  std::size_t at = 0;
  while (at < d.size()) {
    header h;
    if (parse_header(d.subspan(at), 8, h) != header_status::ok)
      break;
    out.push_back(h.type);
    if (h.type != packet_type::initial && h.type != packet_type::handshake &&
        h.type != packet_type::zero_rtt)
      break;
    at += h.length;
  }
  return out;
}

bool carries(std::span<const std::byte> d, packet_type t) {
  for (const auto x : types(d))
    if (x == t)
      return true;
  return false;
}

// A server mid-handshake: the client's first datagram went through, the rest of what it
// sends is dropped (when the tap's rule says so), and the IDs each side chose.
struct mid_handshake {
  harness net;
  int client_sent = 0; // the client's datagrams the tap saw
  header first{};      // the client's first Initial (its fields point into `client_first`)
  std::vector<std::byte> client_first, server_scid;
  packet_key read, write; // the client's Initial keys

  explicit mid_handshake(bool client_handshake_keys = false) {
    net.record = true;
    net.tap = [this](dir d, std::vector<std::byte>&) {
      return d != dir::to_server || ++client_sent == 1;
    };
    REQUIRE(net.start());
    REQUIRE(net.run_until(
        [&] {
          if (net.server.state() != conn_state::handshaking)
            return false;
          if (!client_handshake_keys)
            return true;
          for (const auto& [d, b] : net.log)
            if (d == dir::to_server && carries(b, packet_type::handshake))
              return true;
          return false;
        },
        time::seconds(2)));
    client_first = net.log[0].second;
    REQUIRE(parse_header(client_first, 0, first) == header_status::ok);
    for (const auto& [d, b] : net.log) {
      header sh;
      if (d == dir::to_client && parse_header(b, 0, sh) == header_status::ok) {
        server_scid.assign(sh.scid.begin(), sh.scid.end());
        break;
      }
    }
    initial_keys(net.client.original_dcid(), role::client, read, write);
  }
  mid_handshake(const mid_handshake&) = delete;
  mid_handshake& operator=(const mid_handshake&) = delete;

  void initial_to_server(std::span<const std::byte> f, std::uint64_t pn = 7,
                         std::uint8_t reserved = 0) {
    net.inject(dir::to_server, seal_packet(write, packet_type::initial, net.client.original_dcid(),
                                           first.scid, pn, f, 1200, false, reserved));
  }
  void handshake_to_server(std::span<const std::byte> f, std::uint64_t pn = 7,
                           std::uint8_t reserved = 0) {
    packet_key k;
    REQUIRE(k.install(cipher_suite::aes128_gcm_sha256, net.ctls.secret(level::handshake, true)));
    net.inject(dir::to_server, seal_packet(k, packet_type::handshake, server_scid, first.scid, pn,
                                           f, 1200, false, reserved));
  }
  bool server_violation(std::uint64_t frame) const {
    return net.server.close_reason().code ==
               static_cast<std::uint64_t>(transport_error::protocol_violation) &&
           net.server.close_reason().frame == frame && net.server.state() == conn_state::closing;
  }
};

// A session whose ClientHello fails after writing part of it.
class failing_hello final : public tls_session {
public:
  void set_transport_parameters(std::span<const std::byte>) noexcept override {}
  tls_status start(handshake_sink& sink) noexcept override {
    const std::byte some[16] = {std::byte{1}};
    (void)sink.write_handshake(level::initial, some);
    return tls_status::fail(alert_internal_error);
  }
  tls_status provide(level, std::span<const std::byte>, handshake_sink&) noexcept override {
    return tls_status::ok();
  }
  std::span<const std::byte> peer_transport_parameters() const noexcept override { return {}; }
  bool complete() const noexcept override { return false; }
};

// A stateless reset to `cid` (the keys are the harness's static key, which both sides use).
std::vector<std::byte> reset_for(const harness& h, std::span<const std::byte> cid) {
  std::array<std::byte, reset_token_size> token{};
  stateless_reset_token(h.key, cid, token);
  std::vector<std::byte> out(43);
  std::array<std::byte, 43> random{};
  random.fill(std::byte{0x5a});
  REQUIRE(write_stateless_reset(out, out.size(), token, random) == out.size());
  return out;
}

} // namespace

TEST_CASE("quic handshake: packets of a level whose keys are gone are dropped without effect") {
  established<> e;
  // The client's Initial and Handshake keys (the server discarded its own).
  packet_key ini_r, ini_w, hs;
  initial_keys(e.h.client.original_dcid(), role::client, ini_r, ini_w);
  REQUIRE(hs.install(e.suite, e.h.ctls.secret(level::handshake, true)));
  const auto before = e.h.server.statistics();
  const auto ping = hex("01");
  e.h.inject(dir::to_server,
             seal_packet(ini_w, packet_type::initial, e.server_cid, e.client_cid, 50, ping, 1200));
  e.h.inject(dir::to_server,
             seal_packet(hs, packet_type::handshake, e.server_cid, e.client_cid, 50, ping, 1200));
  const auto& after = e.h.server.statistics();
  CHECK_EQ(after.no_keys, before.no_keys + 2);
  CHECK_EQ(after.packets_received, before.packets_received);
  CHECK(e.h.server.state() == conn_state::established);
  // And the client's levels, from the server's keys.
  packet_key s_ini_r, s_ini_w, shs;
  initial_keys(e.h.client.original_dcid(), role::server, s_ini_r, s_ini_w);
  REQUIRE(shs.install(e.suite, e.h.stls.secret(level::handshake, true)));
  const auto cbefore = e.h.client.statistics();
  e.h.inject(dir::to_client,
             seal_packet(s_ini_w, packet_type::initial, e.client_cid, e.server_cid, 50, ping));
  e.h.inject(dir::to_client,
             seal_packet(shs, packet_type::handshake, e.client_cid, e.server_cid, 50, ping));
  CHECK_EQ(e.h.client.statistics().no_keys, cbefore.no_keys + 2);
  CHECK(e.h.client.state() == conn_state::established);
  // Nothing answers them: no long-header packet goes either way from here.
  e.h.log.clear();
  e.h.record = true;
  REQUIRE(e.h.settle(time::milliseconds(200)));
  for (const auto& [d, b] : e.h.log)
    CHECK(!is_long_header(b[0]));
}

TEST_CASE("quic handshake: Initial keys go at the client's first Handshake packet and the "
          "server's first received (RFC 9001 4.9.1)") {
  harness h;
  bool client_sent_handshake = false;
  std::size_t client_initials_after = 0, client_initials_before = 0;
  std::size_t server_initials_after = 0, server_initials_before = 0;
  h.tap = [&](dir d, std::vector<std::byte>& b) {
    const bool initial = carries(b, packet_type::initial);
    if (d == dir::to_server) {
      (client_sent_handshake ? client_initials_after : client_initials_before) += initial;
      client_sent_handshake = client_sent_handshake || carries(b, packet_type::handshake);
    } else {
      // The server's address validation is its first Handshake packet received (8.1).
      (h.server.address_validated() ? server_initials_after : server_initials_before) += initial;
    }
    return true;
  };
  REQUIRE(h.handshake());
  CHECK(client_initials_before > 0u);
  CHECK(server_initials_before > 0u);
  CHECK_EQ(client_initials_after, 0u);
  CHECK_EQ(server_initials_after, 0u);
}

TEST_CASE("quic handshake: Handshake keys go when the handshake is confirmed (RFC 9001 "
          "4.9.2)") {
  harness h;
  std::size_t client_after = 0, client_before = 0, server_after = 0, server_before = 0;
  h.tap = [&](dir d, std::vector<std::byte>& b) {
    const bool hs = carries(b, packet_type::handshake);
    if (d == dir::to_server)
      (h.client.handshake_confirmed() ? client_after : client_before) += hs;
    else
      (h.server.handshake_confirmed() ? server_after : server_before) += hs;
    return true;
  };
  REQUIRE(h.handshake());
  const auto id = *h.client.open_stream(stream_kind::bidi);
  transfer t{h.client, h.server, id, pattern(5000)};
  REQUIRE(h.run_until([&] { return t.pump(); }));
  CHECK(client_before > 0u);
  CHECK(server_before > 0u);
  CHECK_EQ(client_after, 0u);
  CHECK_EQ(server_after, 0u);
}

TEST_CASE("quic handshake: a server does not process 1-RTT packets before its handshake "
          "completes (RFC 9001 5.7)") {
  harness net;
  bool hold = true;
  // The client's Handshake packets (its Finished) are lost while `hold`.
  net.tap = [&](dir d, std::vector<std::byte>& b) {
    return !(hold && d == dir::to_server && carries(b, packet_type::handshake));
  };
  REQUIRE(net.start());
  REQUIRE(net.run_until([&] { return net.client.state() == conn_state::established; },
                        time::seconds(2)));
  REQUIRE(net.server.state() == conn_state::handshaking);
  packet_key k;
  REQUIRE(k.install(cipher_suite::aes128_gcm_sha256, net.ctls.secret(level::application, true)));
  const auto before = net.server.statistics();
  // To the server's own first connection ID.
  std::vector<std::byte> dcid;
  {
    std::array<connection_id, max_local_cids + 1> ids{};
    REQUIRE(net.server.routing_cids(ids) >= 1);
    dcid.assign(ids[0].bytes().begin(), ids[0].bytes().end());
  }
  net.inject(dir::to_server,
             seal_packet(k, packet_type::one_rtt, dcid, {}, 0, stream_frame(0, 0, 4, true)));
  CHECK_EQ(net.server.statistics().no_keys, before.no_keys + 1);
  CHECK_EQ(net.server.statistics().packets_received, before.packets_received);
  CHECK(net.events(net.server).empty());
  // The Finished gets through: the handshake completes and streams work.
  hold = false;
  REQUIRE(net.run_until(
      [&] { return net.server.handshake_confirmed() && net.client.handshake_confirmed(); }));
  const auto id = *net.client.open_stream(stream_kind::bidi);
  transfer t{net.client, net.server, id, pattern(100)};
  REQUIRE(net.run_until([&] { return t.pump(); }));
}

TEST_CASE("quic handshake: a 0-RTT packet is dropped, counted, and changes nothing") {
  established<> e;
  packet_key k;
  REQUIRE(k.install(e.suite, e.h.ctls.secret(level::application, true)));
  auto p = seal_packet(k, packet_type::handshake, e.server_cid, e.client_cid, 3, hex("01"), 1200);
  p[0] = static_cast<std::byte>((static_cast<std::uint8_t>(p[0]) & 0xcf) | 0x10); // type 0-RTT
  header hd;
  REQUIRE(parse_header(p, 8, hd) == header_status::ok);
  REQUIRE(hd.type == packet_type::zero_rtt);
  const auto before = e.h.server.statistics();
  e.h.inject(dir::to_server, p);
  CHECK_EQ(e.h.server.statistics().unsupported, before.unsupported + 1);
  CHECK_EQ(e.h.server.statistics().packets_received, before.packets_received);
  CHECK(e.h.server.state() == conn_state::established);
  // A 0-RTT packet before a 1-RTT one in a datagram does not stop the 1-RTT one.
  REQUIRE(k.install(e.suite, e.h.ctls.secret(level::application, true)));
  auto both = p;
  const auto one = seal_packet(k, packet_type::one_rtt, e.server_cid, {}, e.pn++, hex("01"));
  both.insert(both.end(), one.begin(), one.end());
  e.h.inject(dir::to_server, both);
  CHECK_EQ(e.h.server.statistics().packets_received, before.packets_received + 1);
}

TEST_CASE("quic handshake: frames Initial and Handshake packets do not allow are "
          "PROTOCOL_VIOLATION (12.4)") {
  std::array<std::byte, reset_token_size> token{};
  std::array<std::byte, 8> data{};
  const std::vector<std::pair<std::uint64_t, std::vector<std::byte>>> table = {
      {0x1d, frames([](writer& w) { write_connection_close(w, true, 1, 0, {}); })},
      {0x18, frames([&](writer& w) {
         write_new_connection_id(w, 1, 0, hex("0102030405060708"), token);
       })},
      {0x10, frames([](writer& w) { write_max_data(w, 100000); })},
      {0x11, frames([](writer& w) { write_max_stream_data(w, 0, 100000); })},
      {0x12, frames([](writer& w) { write_max_streams(w, stream_kind::bidi, 10); })},
      {0x13, frames([](writer& w) { write_max_streams(w, stream_kind::uni, 10); })},
      {0x14, frames([](writer& w) { write_data_blocked(w, 10); })},
      {0x15, frames([](writer& w) { write_stream_data_blocked(w, 0, 10); })},
      {0x16, frames([](writer& w) { write_streams_blocked(w, stream_kind::bidi, 1); })},
      {0x17, frames([](writer& w) { write_streams_blocked(w, stream_kind::uni, 1); })},
      {0x04, frames([](writer& w) { write_reset_stream(w, 0, 1, 0); })},
      {0x05, frames([](writer& w) { write_stop_sending(w, 0, 1); })},
      {0x19, frames([](writer& w) { write_retire_connection_id(w, 0); })},
      {0x1a, frames([&](writer& w) { write_path_frame(w, frame_type::path_challenge, data); })},
      {0x1b, frames([&](writer& w) { write_path_frame(w, frame_type::path_response, data); })},
      {0x1e, frames([](writer& w) { w.u8(0x1e); })},
  };
  for (const auto& [type, f] : table) {
    mid_handshake m;
    m.initial_to_server(f);
    CHECK(m.server_violation(type));
  }
  // In a Handshake packet too.
  {
    mid_handshake m(true);
    m.handshake_to_server(table[2].second);
    CHECK(m.server_violation(0x10));
  }
  {
    mid_handshake m(true);
    m.handshake_to_server(table[0].second);
    CHECK(m.server_violation(0x1d));
  }
  // What the levels allow goes through: PING, PADDING, and a transport CONNECTION_CLOSE.
  mid_handshake ok;
  ok.initial_to_server(hex("0100"));
  CHECK(ok.net.server.state() == conn_state::handshaking);
  ok.initial_to_server(frames([](writer& w) { write_connection_close(w, false, 1, 0, {}); }), 8);
  CHECK(ok.net.server.state() == conn_state::draining);
}

TEST_CASE("quic handshake: reserved bits set in an Initial or Handshake packet are "
          "PROTOCOL_VIOLATION (17.2)") {
  for (const std::uint8_t reserved : {std::uint8_t{1}, std::uint8_t{2}, std::uint8_t{3}}) {
    mid_handshake m;
    m.initial_to_server(hex("01"), 7, reserved);
    CHECK(m.server_violation(0));
  }
  {
    mid_handshake m(true);
    m.handshake_to_server(hex("01"), 7, 2);
    CHECK(m.server_violation(0));
  }
  // The twin: both bits clear, the same packet is taken.
  mid_handshake m;
  m.initial_to_server(hex("01"));
  CHECK(m.net.server.state() == conn_state::handshaking);
}

TEST_CASE("quic handshake: an Initial or Handshake packet with no frames is PROTOCOL_VIOLATION "
          "(12.4)") {
  {
    // The datagram is padded after the packet, which has no frames at all.
    mid_handshake m;
    auto d = seal_packet(m.write, packet_type::initial, m.net.client.original_dcid(), m.first.scid,
                         7, {});
    d.resize(1200);
    m.net.inject(dir::to_server, d);
    CHECK(m.server_violation(0));
  }
  mid_handshake m(true);
  packet_key k;
  REQUIRE(k.install(cipher_suite::aes128_gcm_sha256, m.net.ctls.secret(level::handshake, true)));
  m.net.inject(dir::to_server,
               seal_packet(k, packet_type::handshake, m.server_scid, m.first.scid, 7, {}));
  CHECK(m.server_violation(0));
}

TEST_CASE("quic handshake: a ClientHello that fails to build sends no packet (RFC 9001 4.8)") {
  harness h;
  failing_hello tls;
  h.client_tls = &tls;
  CHECK(!h.start());
  CHECK(h.client.state() == conn_state::closed);
  CHECK_EQ(h.client.close_reason().code,
           static_cast<std::uint64_t>(crypto_alert(alert_internal_error)));
  std::array<std::byte, 1500> out{};
  CHECK_EQ(h.client.send(out, h.now).size, 0u);
  CHECK(h.client.next_timeout() == instant::max());
  REQUIRE(h.settle(time::seconds(1)));
  CHECK_EQ(h.client_datagrams, 0u);
}

TEST_CASE("quic version negotiation: one after another server packet is ignored (6.2)") {
  mid_handshake m;
  REQUIRE(m.net.run_until([&] { return m.net.client.statistics().packets_received > 0; },
                          time::seconds(1)));
  std::array<std::byte, 64> vn{};
  const std::uint32_t others[] = {0xff00001d, 0x0a0a0a0a};
  const std::size_t n = write_version_negotiation(vn, m.first.dcid, m.first.scid, others, 0);
  m.net.inject(dir::to_client, std::span(vn.data(), n));
  CHECK_EQ(m.net.client.statistics().unsupported, 1u);
  CHECK(m.net.client.state() != conn_state::closed);
  CHECK(!m.net.client.close_reason().version_negotiation);
  m.net.tap = {};
  REQUIRE(m.net.run_until([&] { return m.net.client.handshake_confirmed(); }));
}

TEST_CASE("quic retry: a Retry after another server packet is ignored (17.2.5.2)") {
  mid_handshake m;
  REQUIRE(m.net.run_until([&] { return m.net.client.statistics().packets_received > 0; },
                          time::seconds(1)));
  std::array<std::byte, 256> retry{};
  const std::size_t n = write_retry(retry, m.first.scid, hex("0909090909090909"), m.first.dcid,
                                    hex("0102030405060708"), 0);
  REQUIRE(n > 0);
  REQUIRE(verify_retry(std::span(retry.data(), n), m.first.dcid));
  m.net.inject(dir::to_client, std::span(retry.data(), n));
  CHECK_EQ(m.net.client.statistics().unsupported, 1u);
  m.net.tap = {};
  REQUIRE(m.net.run_until([&] { return m.net.client.handshake_confirmed(); }));
  CHECK(!m.net.client.peer_parameters().has_retry_scid);
}

TEST_CASE("quic retry: a Retry with an empty token is discarded (17.2.5.2)") {
  harness h;
  REQUIRE(h.start());
  std::array<std::byte, 1500> out{};
  const auto d = h.client.send(out, h.now);
  header hd;
  REQUIRE(parse_header(std::span(out.data(), d.size), 0, hd) == header_status::ok);
  const std::vector<std::byte> odcid(hd.dcid.begin(), hd.dcid.end()),
      scid(hd.scid.begin(), hd.scid.end());
  std::array<std::byte, 256> retry{};
  std::size_t n = write_retry(retry, scid, hex("0909090909090909"), odcid, {}, 0);
  REQUIRE(n > 0);
  h.inject(dir::to_client, std::span(retry.data(), n));
  CHECK_EQ(h.client.statistics().unsupported, 1u);
  CHECK_EQ(h.client.send(out, h.now).size, 0u); // nothing to send again
  // The same Retry with a token is taken: the next Initial carries it.
  n = write_retry(retry, scid, hex("0909090909090909"), odcid, hex("aabb"), 0);
  h.inject(dir::to_client, std::span(retry.data(), n));
  CHECK_EQ(h.client.statistics().unsupported, 1u);
  const auto d2 = h.client.send(out, h.now);
  REQUIRE(parse_header(std::span(out.data(), d2.size), 0, hd) == header_status::ok);
  CHECK(same(hd.token, hex("aabb")));
  CHECK(same(hd.dcid, hex("0909090909090909")));
}

TEST_CASE("quic key update: no second update until a packet of the new phase is acknowledged") {
  established<> e;
  const bool phase = e.h.client.key_phase();
  REQUIRE(e.h.client.update_keys());
  CHECK(e.h.client.key_phase() != phase);
  CHECK(!e.h.client.update_keys()); // nothing of the new phase acknowledged yet
  CHECK(e.h.client.key_phase() != phase);
  // A packet of the new phase goes and is acknowledged; the server follows.
  REQUIRE(e.h.client.write(0, hex("07"), io::write_option::flush).has_value());
  REQUIRE(e.h.run_until([&] { return e.h.server.key_phase() != phase; }, time::seconds(2)));
  REQUIRE(e.h.settle(time::milliseconds(300)));
  CHECK(e.h.client.update_keys());
  CHECK(e.h.client.key_phase() == phase);
  CHECK_EQ(e.h.client.statistics().key_updates, 2u);
}

TEST_CASE("quic key update: the side that followed one starts none until a packet of the new "
          "phase is acknowledged (RFC 9001 6.1)") {
  established<> e;
  const bool phase = e.h.server.key_phase();
  REQUIRE(e.h.server.update_keys());
  REQUIRE(e.h.server.write(0, hex("07"), io::write_option::flush).has_value());
  // The client follows the server's update; nothing it sent in the new phase is
  // acknowledged yet.
  REQUIRE(e.h.run_until([&] { return e.h.client.key_phase() != phase; }, time::seconds(2)));
  CHECK(!e.h.client.update_keys());
  CHECK(e.h.client.key_phase() != phase);
  // Once its packet of the new phase is acknowledged, it may.
  REQUIRE(e.h.client.write(0, hex("08"), io::write_option::flush).has_value());
  REQUIRE(e.h.settle(time::milliseconds(300)));
  CHECK(e.h.client.update_keys());
  CHECK(e.h.client.key_phase() == phase);
}

TEST_CASE("quic key update: none before the handshake is confirmed (RFC 9001 6.1)") {
  harness h;
  bool hold = true;
  // The server's 1-RTT packets (HANDSHAKE_DONE among them) are lost while `hold`.
  h.tap = [&](dir d, std::vector<std::byte>& b) {
    return !(hold && d == dir::to_client && carries(b, packet_type::one_rtt));
  };
  REQUIRE(h.start());
  CHECK(!h.client.update_keys());
  REQUIRE(
      h.run_until([&] { return h.client.state() == conn_state::established; }, time::seconds(2)));
  REQUIRE(!h.client.handshake_confirmed());
  CHECK(!h.client.update_keys());
  CHECK_EQ(h.client.statistics().key_updates, 0u);
  hold = false;
  REQUIRE(h.run_until([&] { return h.client.handshake_confirmed(); }, time::seconds(5)));
  CHECK(h.client.update_keys());
}

TEST_CASE("quic key update: the previous read key goes some 3 PTOs after the update "
          "(RFC 9001 6.5)") {
  established<> e;
  e.h.record = true;
  REQUIRE(e.h.client.write(0, hex("07"), io::write_option::flush).has_value());
  REQUIRE(e.h.settle(time::milliseconds(100)));
  std::vector<std::byte> old;
  for (const auto& [d, b] : e.h.log)
    if (d == dir::to_server && !is_long_header(b[0]))
      old = b;
  REQUIRE(!old.empty());
  const bool phase = e.h.server.key_phase();
  REQUIRE(e.h.client.update_keys());
  REQUIRE(e.h.client.write(0, hex("08"), io::write_option::flush).has_value());
  REQUIRE(e.h.run_until([&] { return e.h.server.key_phase() != phase; }, time::seconds(2)));
  // Soon after, an old-phase packet still opens (here a repeat: counted as one).
  auto before = e.h.server.statistics();
  e.h.inject(dir::to_server, old);
  CHECK_EQ(e.h.server.statistics().duplicates, before.duplicates + 1);
  CHECK_EQ(e.h.server.statistics().decrypt_failures, before.decrypt_failures);
  // Well past three PTOs the key is gone: the same packet fails to open.
  const duration pto = e.h.server.rtt().pto_base() + time::milliseconds(25);
  REQUIRE(e.h.settle(pto * 4));
  before = e.h.server.statistics();
  e.h.inject(dir::to_server, old);
  CHECK_EQ(e.h.server.statistics().duplicates, before.duplicates);
  CHECK_EQ(e.h.server.statistics().decrypt_failures, before.decrypt_failures + 1);
  CHECK(e.h.server.state() == conn_state::established);
}

TEST_CASE("quic key update: a flipped key phase that fails to open is not an update (RFC 9001 "
          "6.3)") {
  established<> e;
  const bool phase = e.h.server.key_phase();
  packet_key k;
  REQUIRE(k.install(e.suite, e.h.ctls.secret(level::application, true)));
  auto before = e.h.server.statistics();
  // Sealed with the current key, but with the other key phase bit: it does not open.
  e.h.inject(dir::to_server, seal_packet(k, packet_type::one_rtt, e.server_cid, {}, e.pn++,
                                         hex("01"), 0, !e.h.client.key_phase()));
  CHECK_EQ(e.h.server.statistics().decrypt_failures, before.decrypt_failures + 1);
  CHECK(e.h.server.key_phase() == phase);
  CHECK_EQ(e.h.server.statistics().key_updates, 0u);
  // The current phase still opens, and a real update opens at once: the next keys were
  // ready before the first packet that needed them.
  REQUIRE(e.h.client.write(0, hex("07"), io::write_option::flush).has_value());
  REQUIRE(e.h.run_until([&] {
    std::array<std::byte, 8> b{};
    bool fin = false;
    auto r = e.h.server.read(0, b, fin);
    return r && *r == 1;
  }));
  before = e.h.server.statistics();
  REQUIRE(e.h.client.update_keys());
  REQUIRE(e.h.client.write(0, hex("08"), io::write_option::flush).has_value());
  REQUIRE(e.h.run_until([&] { return e.h.server.key_phase() != phase; }, time::seconds(2)));
  CHECK_EQ(e.h.server.statistics().decrypt_failures, before.decrypt_failures);
}

TEST_CASE("quic stateless reset: a server recognises one from its client (10.3.1)") {
  for (const bool right : {true, false}) {
    harness net;
    REQUIRE(net.handshake());
    // After the client moves, the server sends to an ID the client issued with a token.
    REQUIRE(net.client.migrate(1));
    REQUIRE(net.run_until(
        [&] {
          return net.client.local_path() == 1 && net.server.peer_address() == net.client_addr[1];
        },
        time::seconds(10)));
    net.record = true;
    const auto id = *net.client.open_stream(stream_kind::bidi);
    transfer t{net.client, net.server, id, pattern(10)};
    t.last = io::write_option::flush;
    REQUIRE(net.run_until([&] {
      (void)t.pump();
      for (const auto& [d, b] : net.log)
        if (d == dir::to_client && !is_long_header(b[0]))
          return true;
      return false;
    }));
    std::vector<std::byte> cid;
    for (const auto& [d, b] : net.log)
      if (d == dir::to_client && !is_long_header(b[0]))
        cid.assign(b.begin() + 1, b.begin() + 9);
    // The client "lost its state": a reset with that ID's token (or another's).
    if (!right)
      cid[0] ^= std::byte{1};
    net.inject(dir::to_server, reset_for(net, cid), 1);
    if (right) {
      CHECK(net.server.state() == conn_state::draining);
      CHECK(net.server.close_reason().reset);
      CHECK(!net.server.close_reason().local);
      CHECK_EQ(net.server.statistics().stateless_resets, 1u);
    } else {
      CHECK(net.server.state() == conn_state::established);
      CHECK_EQ(net.server.statistics().stateless_resets, 0u);
    }
  }
}

TEST_CASE("quic stateless reset: one that arrives while draining keeps the close reason "
          "(10.3.1)") {
  for (const bool draining : {true, false}) {
    established<> e;
    const auto reset = reset_for(e.h, e.server_cid);
    if (draining) {
      e.h.server.close(7);
      REQUIRE(e.h.run_until([&] { return e.h.client.state() == conn_state::draining; },
                            time::seconds(2)));
    }
    e.h.inject(dir::to_client, reset);
    if (draining) {
      CHECK(e.h.client.state() == conn_state::draining);
      CHECK(e.h.client.close_reason().app);
      CHECK_EQ(e.h.client.close_reason().code, 7u);
      CHECK(!e.h.client.close_reason().reset);
      // And after draining.
      REQUIRE(e.h.run_until([&] { return e.h.client.state() == conn_state::closed; },
                            time::seconds(5)));
      e.h.inject(dir::to_client, reset);
      CHECK_EQ(e.h.client.close_reason().code, 7u);
      CHECK(!e.h.client.close_reason().reset);
    } else {
      // The same datagram before any close is a reset: the token is the right one.
      CHECK(e.h.client.state() == conn_state::draining);
      CHECK(e.h.client.close_reason().reset);
    }
  }
}

TEST_CASE("quic handshake: a client with nothing in flight probes until the server has its "
          "address (RFC 9002 6.2.2.1)") {
  harness h;
  int server_datagrams = 0;
  std::vector<std::pair<instant, std::vector<std::byte>>> sent;
  // The server's first datagram arrives cut to its Initial (an ACK and the ServerHello);
  // everything after it is lost.
  h.tap = [&](dir d, std::vector<std::byte>& b) {
    if (d == dir::to_server) {
      sent.emplace_back(h.now, b);
      return true;
    }
    if (++server_datagrams > 1)
      return false;
    header sh;
    REQUIRE(parse_header(b, 0, sh) == header_status::ok);
    REQUIRE(sh.type == packet_type::initial);
    b.resize(sh.length);
    return true;
  };
  REQUIRE(h.start());
  REQUIRE(h.settle(time::seconds(8)));
  // The client's Initial was acknowledged: nothing ack-eliciting is in flight, yet it
  // probes, with a Handshake packet (it has the keys), backing off each time.
  CHECK(h.client.statistics().pto_count >= 3u);
  std::vector<std::pair<instant, bool>> probes; // after the ACK-only answer to the Initial
  for (std::size_t i = 2; i < sent.size(); ++i)
    probes.emplace_back(sent[i].first, carries(sent[i].second, packet_type::handshake));
  REQUIRE(probes.size() >= 3u);
  CHECK(probes[0].second);
  const auto gap1 = probes[1].first - probes[0].first, gap2 = probes[2].first - probes[1].first;
  CHECK(gap2 >= gap1 * 2 - time::milliseconds(1));
  CHECK(h.client.state() == conn_state::handshaking);
}

TEST_CASE("quic handshake: no 1-RTT PTO before the handshake is confirmed, one after "
          "(RFC 9002 6.2.1)") {
  harness net;
  // Everything 1-RTT the server sends is lost (its HANDSHAKE_DONE and its ACKs) but one
  // datagram `pass` lets through; its Initial and Handshake packets arrive. The server
  // never acknowledges the client's Finished (it drops its Handshake keys on completing),
  // so the client's Handshake PTO runs until HANDSHAKE_DONE.
  bool pass = false;
  std::vector<std::pair<instant, std::vector<std::byte>>> client_sent;
  net.tap = [&](dir way, std::vector<std::byte>& datagram) {
    if (way == dir::to_server) {
      client_sent.emplace_back(net.now, datagram);
      return true;
    }
    if (pass) {
      pass = false;
      return carries(datagram, packet_type::one_rtt);
    }
    std::size_t at = 0;
    while (at < datagram.size()) {
      header sh;
      if (parse_header(std::span(datagram).subspan(at), 8, sh) != header_status::ok ||
          sh.type == packet_type::one_rtt)
        break;
      at += sh.length;
    }
    datagram.resize(at);
    return at != 0;
  };
  REQUIRE(net.start());
  stream_id id{};
  const auto opened = [&] {
    const auto r = net.client.open_stream(stream_kind::bidi);
    if (r)
      id = *r;
    return r.has_value();
  };
  REQUIRE(net.run_until(opened, time::seconds(5)));
  const std::byte data[100]{};
  // The datagrams sent after `from` with a 1-RTT packet, and those with a Handshake one.
  const auto probes_after = [&](instant from) {
    std::pair<std::size_t, std::size_t> seen{};
    for (const auto& [at, datagram] : client_sent)
      if (at > from) {
        seen.first += carries(datagram, packet_type::one_rtt) ? 1 : 0;
        seen.second += carries(datagram, packet_type::handshake) ? 1 : 0;
      }
    return seen;
  };
  REQUIRE(net.client.write(id, data, io::write_option::flush));
  const instant wrote = net.now; // the Finished and the data go now
  REQUIRE(net.settle(time::seconds(4)));
  // Not confirmed, its 1-RTT data unacknowledged: its probes are Handshake packets alone,
  // backed off. Past the first, the Handshake PTO's base is later than the 1-RTT data's,
  // so a 1-RTT PTO armed now would come first.
  REQUIRE(!net.client.handshake_confirmed());
  const auto [one_rtt, handshake] = probes_after(wrote);
  CHECK_EQ(one_rtt, 0u);
  CHECK(handshake >= 4u);
  CHECK_EQ(net.client.statistics().pto_count, handshake);
  // Each from the last Handshake packet, twice the gap before: a timer armed from the
  // 1-RTT data's send time would come early.
  std::vector<instant> probe_times{wrote};
  for (const auto& [at, datagram] : client_sent)
    if (at > wrote)
      probe_times.push_back(at);
  for (std::size_t i = 2; i < probe_times.size(); ++i)
    CHECK(probe_times[i] - probe_times[i - 1] >=
          (probe_times[i - 1] - probe_times[i - 2]) * 2 - time::milliseconds(1));
  // One server datagram of 1-RTT (a probe with HANDSHAKE_DONE) confirms the handshake;
  // new data, unacknowledged, then gets a 1-RTT PTO.
  pass = true;
  REQUIRE(net.run_until([&] { return net.client.handshake_confirmed(); }, time::seconds(10)));
  const std::uint64_t ptos = net.client.statistics().pto_count;
  REQUIRE(net.client.write(id, data, io::write_option::flush));
  const instant confirmed_write = net.now;
  REQUIRE(net.settle(time::seconds(4)));
  CHECK(net.client.statistics().pto_count > ptos);
  const auto [one_rtt_late, handshake_late] = probes_after(confirmed_write);
  CHECK(one_rtt_late >= 2u); // the data, then a probe
  CHECK_EQ(handshake_late, 0u);
}

TEST_CASE("quic handshake: a client's PTO backoff is not reset by an ACK before the server "
          "has its address (RFC 9002 6.2.1)") {
  harness h;
  std::vector<instant> sent;
  int server_datagrams = 0;
  // The client's first three Initials get no answer; then the server's answer arrives cut
  // to its Initial (an ACK), and nothing more.
  bool passed = false;
  duration base{};
  h.tap = [&](dir d, std::vector<std::byte>& b) {
    if (d == dir::to_server) {
      sent.push_back(h.now);
      if (passed && base == duration{})
        base = h.client.rtt().pto_base();
      return true;
    }
    ++server_datagrams;
    if (passed || sent.size() < 3)
      return false;
    header sh;
    REQUIRE(parse_header(b, 0, sh) == header_status::ok);
    b.resize(sh.length);
    passed = true;
    return true;
  };
  REQUIRE(h.start());
  REQUIRE(h.settle(time::seconds(30)));
  REQUIRE(passed);
  CHECK(h.client.statistics().pto_count >= 3u);
  // After the ACK, the client's answer (an ACK) goes at once, then its probe: two PTOs
  // backed off still (two expired before the ACK), so four times the base, not one.
  REQUIRE(sent.size() >= 5u);
  REQUIRE(base > duration{});
  const auto gap = sent[4] - sent[3];
  CHECK(gap >= base * 3);
}
