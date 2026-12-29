// Test helpers that speak for either peer of an established pair: the frames of a
// payload, an established harness with the connection IDs each side's short headers
// carry, and 1-RTT packets sealed with the TLS double's secrets and injected.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>
#include <vtr/quic/testing/harness.hpp>
#include <vtr/testing/testing.hpp>

#include "decode.hpp"
#include "util.hpp"

namespace quic_test {

using namespace vtr::quic::testing;

template <class F>
std::vector<std::byte> frames(F&& f) {
  std::vector<std::byte> buf(4096);
  writer w(buf);
  f(w);
  REQUIRE(w.ok());
  buf.resize(w.size());
  return buf;
}

// An established pair, with the connection IDs each side's short headers carry, so a test
// can speak for either peer.
template <class Storage = storage>
struct established {
  basic_harness<Storage> h;
  std::vector<std::byte> server_cid, client_cid;
  std::uint64_t pn = 1'000'000;
  cipher_suite suite;

  explicit established(harness_options o = {},
                       std::function<void(basic_harness<Storage>&)> setup = {})
      : h(o), suite(o.client_tls.suite) {
    if (setup)
      setup(h);
    h.record = true;
    REQUIRE(h.handshake());
    // One exchange each way in 1-RTT.
    const auto id = *h.client.open_stream(stream_kind::bidi);
    REQUIRE(h.client.write(id, hex("01"), vtr::io::write_option::flush).has_value());
    REQUIRE(h.run_until([&] {
      std::array<std::byte, 8> b{};
      bool fin = false;
      auto r = h.server.read(id, b, fin);
      return r && *r == 1;
    }));
    REQUIRE(h.server.write(id, hex("02"), vtr::io::write_option::flush).has_value());
    REQUIRE(h.run_until([&] {
      std::array<std::byte, 8> b{};
      bool fin = false;
      auto r = h.client.read(id, b, fin);
      return r && *r == 1;
    }));
    for (const auto& [d, b] : h.log) {
      if (is_long_header(b[0]))
        continue;
      auto& cid = d == dir::to_server ? server_cid : client_cid;
      const auto& reader = d == dir::to_server ? h.server : h.client;
      cid.assign(b.begin() + 1,
                 b.begin() + 1 + static_cast<std::ptrdiff_t>(reader.local_cid_length()));
    }
    REQUIRE(server_cid.size() == 8);
    REQUIRE(client_cid.size() == h.opts.client_cid_length);
    h.record = false;
  }

  // A 1-RTT packet from the client (its socket `local`) to the server with these frames.
  void to_server(std::span<const std::byte> f, std::uint8_t reserved = 0, std::uint8_t local = 0) {
    packet_key k;
    REQUIRE(k.install(suite, h.ctls.secret(level::application, true)));
    h.inject(dir::to_server,
             seal_packet(k, packet_type::one_rtt, server_cid, {}, pn++, f, 0, h.client.key_phase(),
                         reserved),
             local);
  }
  void to_client(std::span<const std::byte> f) {
    packet_key k;
    REQUIRE(k.install(suite, h.stls.secret(level::application, true)));
    h.inject(dir::to_client, seal_packet(k, packet_type::one_rtt, client_cid, {}, pn++, f, 0,
                                         h.server.key_phase()));
  }

  // The server closed the connection with `e` (frame type `ft` when given).
  bool server_failed(transport_error e) const {
    const auto& c = h.server.close_reason();
    return (h.server.state() == conn_state::closing || h.server.state() == conn_state::closed) &&
           c.local && !c.app && c.code == static_cast<std::uint64_t>(e);
  }
  bool client_failed(transport_error e) const {
    const auto& c = h.client.close_reason();
    return (h.client.state() == conn_state::closing || h.client.state() == conn_state::closed) &&
           c.local && !c.app && c.code == static_cast<std::uint64_t>(e);
  }
  // ... and the client learned it from the server's CONNECTION_CLOSE.
  bool client_told(transport_error e) {
    h.run_until(
        [&] {
          return h.client.state() == conn_state::draining || h.client.state() == conn_state::closed;
        },
        vtr::time::seconds(5));
    CHECK(!h.stalled);
    const auto& c = h.client.close_reason();
    return !c.local && c.code == static_cast<std::uint64_t>(e);
  }
};

template <class E>
eavesdropper app_eavesdropper_for_server(const E& e) {
  eavesdropper ev;
  REQUIRE(ev.keys[2].install(e.suite, e.h.stls.secret(level::application, true)));
  return ev;
}

// Opens every datagram one side sends with that side's 1-RTT write keys, keeps its
// packets, and loses the datagrams `drop` picks. Installed as the harness's tap; the
// datagrams of the other direction pass untouched. Frames put in `add` go at the end of
// the next datagram that is one 1-RTT packet, sealed again under its own packet number:
// a peer's frame that the sender's own packet numbering carries, so the connection goes
// on (an injected packet's number would be acknowledged as one never sent).
struct sniffer {
  eavesdropper ev;
  dir way = dir::to_server;
  std::vector<opened_packet> packets;
  std::size_t datagrams = 0, dropped = 0;
  // Sees the packets of one datagram; true loses it.
  std::function<bool(const std::vector<opened_packet>&)> drop;
  std::vector<std::byte> add;

  bool operator()(dir d, std::vector<std::byte>& b) {
    if (d != way)
      return true;
    ++datagrams;
    auto opened = ev.open(b);
    if (!add.empty() && opened.size() == 1 && opened[0].type == packet_type::one_rtt &&
        opened[0].size == b.size()) {
      auto& p = opened[0];
      p.payload.insert(p.payload.end(), add.begin(), add.end());
      const std::vector<std::byte> dcid(
          b.begin() + 1, b.begin() + 1 + static_cast<std::ptrdiff_t>(ev.short_dcid_len));
      b = seal_packet(ev.keys[2], packet_type::one_rtt, dcid, {}, p.pn, p.payload, 0, p.key_phase);
      p.size = b.size();
      add.clear();
    }
    const bool lose = drop && drop(opened);
    dropped += lose;
    for (auto& p : opened)
      packets.push_back(std::move(p));
    return !lose;
  }
  // The frames of type `t` seen so far, in order (each with the packet it came in).
  std::vector<std::pair<std::uint64_t, frame>> of(frame_type t) const {
    std::vector<std::pair<std::uint64_t, frame>> out;
    for (const auto& p : packets)
      for (const auto& f : p.frames())
        if (f.type == t)
          out.emplace_back(p.pn, f);
    return out;
  }
};

// A sniffer of the client's (to_server) or the server's (to_client) 1-RTT packets.
template <class E>
sniffer sniff(const E& e, dir way) {
  sniffer s;
  s.way = way;
  const auto secret = way == dir::to_server ? e.h.ctls.secret(level::application, true)
                                            : e.h.stls.secret(level::application, true);
  REQUIRE(s.ev.keys[2].install(e.suite, secret));
  if (way == dir::to_client)
    s.ev.short_dcid_len = e.h.client.local_cid_length();
  return s;
}

inline bool has_frame(const std::vector<opened_packet>& ps, frame_type t) {
  for (const auto& p : ps)
    if (p.has(t))
      return true;
  return false;
}

// The types of the packets in a datagram (short headers carry 8-byte IDs here).
inline std::vector<packet_type> types(std::span<const std::byte> d) {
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

inline bool carries(std::span<const std::byte> d, packet_type t) {
  return std::ranges::contains(types(d), t);
}

inline std::vector<std::byte> stream_frame(stream_id id, std::uint64_t off, std::size_t len,
                                           bool fin) {
  return frames([&](writer& w) {
    write_stream_header(w, id, off, len, fin);
    w.zeros(len);
  });
}

} // namespace quic_test
