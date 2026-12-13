// Packet headers, packet numbers, Version Negotiation, Retry and stateless reset.
#include <algorithm>
#include <vtr/crypto/bytes.hpp>
#include <vtr/quic/packet.hpp>
#include <vtr/quic/protection.hpp>

namespace vtr::quic {

header_status parse_header(std::span<const std::byte> d, std::size_t short_dcid_len,
                           header& h) noexcept {
  h = header{};
  reader r(d);
  std::uint8_t first = 0;
  if (!r.u8(first))
    return header_status::malformed;
  if ((first & 0x80) == 0) {
    // Short header (RFC 9000 17.3): the DCID's length is the receiver's to know.
    h.type = packet_type::one_rtt;
    h.version = version_1;
    if (!r.bytes(short_dcid_len, h.dcid))
      return header_status::malformed;
    h.pn_offset = r.position();
    h.length = d.size();
    if ((first & 0x40) == 0)
      return header_status::fixed_bit;
    return h.pn_offset < d.size() ? header_status::ok : header_status::malformed;
  }
  // Long header: the invariant fields (RFC 8999 5.1).
  std::uint64_t version = 0;
  std::uint8_t dlen = 0, slen = 0;
  if (!r.uint(4, version) || !r.u8(dlen) || !r.bytes(dlen, h.dcid) || !r.u8(slen) ||
      !r.bytes(slen, h.scid))
    return header_status::malformed;
  h.version = static_cast<std::uint32_t>(version);
  if (h.version == 0) {
    h.type = packet_type::version_negotiation;
    if (r.remaining() == 0 || r.remaining() % 4 != 0)
      return header_status::malformed;
    (void)r.bytes(r.remaining(), h.versions);
    h.length = d.size();
    return header_status::ok;
  }
  if (h.version != version_1) {
    h.type = packet_type::unknown_version;
    h.length = d.size();
    return header_status::ok;
  }
  if (dlen > max_cid_length || slen > max_cid_length)
    return header_status::malformed;
  const unsigned type = (first >> 4) & 0x03;
  h.type = type == 0   ? packet_type::initial
           : type == 1 ? packet_type::zero_rtt
           : type == 2 ? packet_type::handshake
                       : packet_type::retry;
  const bool fixed = (first & 0x40) != 0;
  if (h.type == packet_type::retry) {
    // The token is everything up to the 16-byte integrity tag.
    if (r.remaining() < aead_tag_size)
      return header_status::malformed;
    (void)r.bytes(r.remaining() - aead_tag_size, h.token);
    h.length = d.size();
    return fixed ? header_status::ok : header_status::fixed_bit;
  }
  if (h.type == packet_type::initial) {
    std::uint64_t tlen = 0;
    if (!r.varint(tlen) || tlen > r.remaining() ||
        !r.bytes(static_cast<std::size_t>(tlen), h.token))
      return header_status::malformed;
  }
  std::uint64_t length = 0;
  if (!r.varint(length) || length > r.remaining())
    return header_status::malformed;
  h.pn_offset = r.position();
  h.length = h.pn_offset + static_cast<std::size_t>(length);
  if (length == 0)
    return header_status::malformed;
  return fixed ? header_status::ok : header_status::fixed_bit;
}

std::size_t packet_number_length(std::uint64_t pn, std::uint64_t largest_acked) noexcept {
  // Twice the distance from the largest acknowledged, so the receiver's window covers it.
  const std::uint64_t unacked = largest_acked == ~std::uint64_t{0} ? pn + 1 : pn - largest_acked;
  const std::uint64_t range = unacked * 2;
  if (range < (std::uint64_t{1} << 8))
    return 1;
  if (range < (std::uint64_t{1} << 16))
    return 2;
  if (range < (std::uint64_t{1} << 24))
    return 3;
  return 4;
}

std::uint64_t decode_packet_number(std::uint64_t largest, std::uint64_t truncated,
                                   std::size_t pn_len) noexcept {
  const std::uint64_t expected = largest == ~std::uint64_t{0} ? 0 : largest + 1;
  const std::uint64_t win = std::uint64_t{1} << (pn_len * 8);
  const std::uint64_t hwin = win / 2;
  const std::uint64_t mask = win - 1;
  const std::uint64_t candidate = (expected & ~mask) | truncated;
  // The comparisons of RFC 9000 A.3, written so nothing wraps below zero or past 2^62.
  if (candidate + hwin <= expected && candidate < (std::uint64_t{1} << 62) - win)
    return candidate + win;
  if (candidate > expected + hwin && candidate >= win)
    return candidate - win;
  return candidate;
}

std::size_t write_version_negotiation(std::span<std::byte> out, std::span<const std::byte> dcid,
                                      std::span<const std::byte> scid,
                                      std::span<const std::uint32_t> versions,
                                      std::uint8_t random) noexcept {
  writer w(out);
  w.u8(0x80 | (random & 0x7f));
  w.uint(0, 4);
  w.u8(static_cast<std::uint8_t>(scid.size()));
  w.bytes(scid);
  w.u8(static_cast<std::uint8_t>(dcid.size()));
  w.bytes(dcid);
  for (const auto v : versions)
    w.uint(v, 4);
  return w.ok() ? w.size() : 0;
}

std::size_t write_retry(std::span<std::byte> out, std::span<const std::byte> dcid,
                        std::span<const std::byte> scid, std::span<const std::byte> odcid,
                        std::span<const std::byte> token, std::uint8_t random) noexcept {
  writer w(out);
  w.u8(0xf0 | (random & 0x0f));
  w.uint(version_1, 4);
  w.u8(static_cast<std::uint8_t>(dcid.size()));
  w.bytes(dcid);
  w.u8(static_cast<std::uint8_t>(scid.size()));
  w.bytes(scid);
  w.bytes(token);
  std::byte* tag = w.reserve(aead_tag_size);
  if (!w.ok())
    return 0;
  const std::size_t body = w.size() - aead_tag_size;
  if (!retry_tag(odcid, out.first(body), std::span<std::byte, 16>(tag, 16)))
    return 0;
  return w.size();
}

bool verify_retry(std::span<const std::byte> packet, std::span<const std::byte> odcid) noexcept {
  if (packet.size() < aead_tag_size)
    return false;
  std::array<std::byte, 16> tag{};
  if (!retry_tag(odcid, packet.first(packet.size() - aead_tag_size), tag))
    return false;
  return crypto::equal(tag, packet.last(aead_tag_size));
}

std::size_t write_stateless_reset(std::span<std::byte> out, std::size_t size,
                                  std::span<const std::byte, reset_token_size> token,
                                  std::span<const std::byte> random) noexcept {
  if (size < min_stateless_reset || size > out.size() || random.size() < size - reset_token_size)
    return 0;
  std::copy_n(random.begin(), size - reset_token_size, out.begin());
  // A short header: form 0, fixed bit 1, the rest unpredictable.
  out[0] = (out[0] & std::byte{0x3f}) | std::byte{0x40};
  std::copy(token.begin(), token.end(), out.begin() + static_cast<std::ptrdiff_t>(size - 16));
  return size;
}

} // namespace vtr::quic
