// Protected packets built by hand, for tests and fuzz targets that play a misbehaving peer
// holding the keys (the test double's secrets, vtr/quic/testing/fake_tls.hpp): any frames,
// any packet number, any reserved bits. Hosted only (std::vector).
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>
#include <vtr/quic/packet.hpp>
#include <vtr/quic/protection.hpp>

namespace vtr::quic::testing {

// Builds one protected packet: a short header to `dcid`, or a long header (Initial or
// Handshake) from `scid`, padded to `pad_to` bytes in all. `frames` is at most about 2000
// octets (the packet's buffer is 2048).
inline std::vector<std::byte> seal_packet(const packet_key& key, packet_type type,
                                          std::span<const std::byte> dcid,
                                          std::span<const std::byte> scid, std::uint64_t pn,
                                          std::span<const std::byte> frames, std::size_t pad_to = 0,
                                          bool key_phase = false, std::uint8_t reserved_bits = 0) {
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

} // namespace vtr::quic::testing
