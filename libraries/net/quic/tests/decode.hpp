// Test helpers that act as an eavesdropper holding the keys: open the packets of a
// datagram and list their frames; and build protected packets with any frames, for
// misbehaving peers.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>
#include <vtr/quic/frame.hpp>
#include <vtr/quic/packet.hpp>
#include <vtr/quic/protection.hpp>

namespace quic_test {

using namespace vtr::quic;

struct opened_packet {
  packet_type type = packet_type::one_rtt;
  std::uint64_t pn = 0;
  std::size_t size = 0;
  bool key_phase = false;
  std::vector<std::byte> payload;
  std::vector<frame> frames() const {
    std::vector<frame> out;
    reader r(payload);
    while (!r.empty()) {
      frame f;
      if (parse_frame(r, f) != transport_error::no_error)
        break;
      out.push_back(f);
    }
    return out;
  }
  bool has(frame_type t) const {
    for (const auto& f : frames())
      if (f.type == t)
        return true;
    return false;
  }
};

// Keys per level for one direction (the sender's write keys).
struct eavesdropper {
  packet_key keys[3];
  packet_key next_app; // the next phase, for key updates
  std::size_t short_dcid_len = 8;
  std::uint64_t largest[3] = {~std::uint64_t{0}, ~std::uint64_t{0}, ~std::uint64_t{0}};

  std::vector<opened_packet> open(std::span<const std::byte> datagram) {
    std::vector<opened_packet> out;
    std::vector<std::byte> d(datagram.begin(), datagram.end());
    std::size_t at = 0;
    while (at < d.size()) {
      const std::span<std::byte> rest(d.data() + at, d.size() - at);
      header h;
      if (parse_header(rest, short_dcid_len, h) != header_status::ok)
        break;
      std::size_t lv = 2;
      if (h.type == packet_type::initial)
        lv = 0;
      else if (h.type == packet_type::handshake)
        lv = 1;
      else if (h.type != packet_type::one_rtt)
        break;
      const std::span<std::byte> pkt = rest.first(h.length);
      at += h.length;
      if (!keys[lv].valid())
        continue;
      std::vector<std::byte> copy(pkt.begin(), pkt.end());
      const std::size_t pn_len = unprotect_header(keys[lv], copy, h.pn_offset);
      if (pn_len == 0)
        continue;
      std::uint64_t truncated = 0;
      for (std::size_t i = 0; i < pn_len; ++i)
        truncated = (truncated << 8) | static_cast<std::uint8_t>(copy[h.pn_offset + i]);
      const std::uint64_t pn = decode_packet_number(largest[lv], truncated, pn_len);
      const std::size_t hdr = h.pn_offset + pn_len;
      if (copy.size() < hdr + 16)
        continue;
      const std::span<std::byte> body(copy.data() + hdr, copy.size() - hdr);
      opened_packet o;
      o.type = h.type;
      o.pn = pn;
      o.size = h.length;
      o.key_phase = (static_cast<std::uint8_t>(copy[0]) & 0x04) != 0;
      bool ok = keys[lv].open(pn, std::span(copy.data(), hdr), body, body.first(body.size() - 16));
      if (!ok && lv == 2 && next_app.valid())
        ok = next_app.open(pn, std::span(copy.data(), hdr), body, body.first(body.size() - 16));
      if (!ok)
        continue;
      o.payload.assign(body.begin(), body.end() - 16);
      if (largest[lv] == ~std::uint64_t{0} || pn > largest[lv])
        largest[lv] = pn;
      out.push_back(std::move(o));
    }
    return out;
  }
};

// Builds one protected packet: a short header to `dcid`, or a long header (Initial or
// Handshake) from `scid`, padded to `pad_to` bytes in all.
inline std::vector<std::byte> seal_packet(const packet_key& key, packet_type type,
                                          std::span<const std::byte> dcid,
                                          std::span<const std::byte> scid, std::uint64_t pn,
                                          std::span<const std::byte> frames,
                                          std::size_t pad_to = 0, bool key_phase = false,
                                          std::uint8_t reserved_bits = 0) {
  std::vector<std::byte> out(2048);
  writer w(out);
  std::byte* length_at = nullptr;
  if (type == packet_type::one_rtt) {
    w.u8(static_cast<std::uint8_t>(0x40 | (key_phase ? 4 : 0) | (reserved_bits << 3) | 3));
    w.bytes(dcid);
  } else {
    const std::uint8_t t = type == packet_type::initial ? 0 : 2;
    w.u8(static_cast<std::uint8_t>(0xc0 | (t << 4) | (reserved_bits << 2) | 3));
    w.uint(version_1, 4);
    w.u8(static_cast<std::uint8_t>(dcid.size()));
    w.bytes(dcid);
    w.u8(static_cast<std::uint8_t>(scid.size()));
    w.bytes(scid);
    if (type == packet_type::initial)
      w.varint(0);
    length_at = w.reserve(2);
  }
  const std::size_t pn_at = w.size();
  w.uint(pn & 0xffffffff, 4);
  const std::size_t hdr = w.size();
  w.bytes(frames);
  std::size_t body = frames.size();
  if (pad_to > hdr + body + 16) {
    w.zeros(pad_to - hdr - body - 16);
    body = pad_to - hdr - 16;
  }
  // A 4-byte packet number leaves room for the header protection sample even with an
  // empty payload (a packet with no frames, for the tests that need one).
  if (length_at)
    put_varint_at(length_at, 4 + body + 16, 2);
  out.resize(hdr + body + 16);
  const std::span<std::byte> b(out.data() + hdr, body + 16);
  (void)key.seal(pn, std::span(out.data(), hdr), b.first(body), b);
  (void)protect_header(key, out, pn_at, 4);
  return out;
}

} // namespace quic_test
