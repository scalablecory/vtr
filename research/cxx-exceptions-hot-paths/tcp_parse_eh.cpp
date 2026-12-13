// Exceptions variant of tcp::parse (libraries/net/tcp/src/tcp.cpp at 498d85e8), for
// research/cxx-exceptions-hot-paths.md: a short, misframed or corrupted segment throws
// bad_segment instead of returning std::nullopt. The segment is returned by value.
// connection::on_segment (tcp_input.cpp) has no failure to throw: every early return
// there is a protocol outcome (drop, challenge ACK, RST), so it has no variant; the
// measurement compiles it unchanged with -fexceptions.
#include "tcp_parse_eh.hpp"

#include <vtr/ip/ipv4.hpp>

namespace vtr::tcp::eh_proto {
namespace {
[[noreturn, gnu::cold, gnu::noinline]] void fail() { throw bad_segment{}; }
} // namespace

segment parse(std::span<const std::byte> d, io::ipv4_address src, io::ipv4_address dst,
              bool verify_checksum) {
  if (d.size() < header_size)
    fail();
  const std::size_t off = (std::to_integer<std::size_t>(d[12]) >> 4) * 4;
  if (off < header_size || off > d.size())
    fail();
  if (verify_checksum) {
    auto sum =
        ip::pseudo_header_sum(src, dst, ip::proto::tcp, static_cast<std::uint16_t>(d.size()));
    if (ip::checksum_fold(ip::checksum_add(sum, d)) != 0)
      fail();
  }
  segment s;
  s.source_port = load_be16(d.data());
  s.destination_port = load_be16(d.data() + 2);
  s.sequence = {load_be32(d.data() + 4)};
  s.acknowledgment = {load_be32(d.data() + 8)};
  s.flags = std::to_integer<std::uint8_t>(d[13]) & (has_ecn ? 0xff : 0x3f);
  s.window = load_be16(d.data() + 14);
  s.urgent = load_be16(d.data() + 18);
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

} // namespace vtr::tcp::eh_proto
