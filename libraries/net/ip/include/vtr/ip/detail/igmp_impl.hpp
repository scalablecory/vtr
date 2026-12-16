// The bodies of igmp.hpp's parser and builders (vtr/ip/igmp.hpp, which declares them with
// their contracts). Part of igmp.hpp, which includes it at its end; included first, it
// includes igmp.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/ip/igmp.hpp> // IWYU pragma: keep

namespace vtr::ip::igmp {

inline std::optional<query> parse_query(std::span<const std::byte> msg) noexcept {
  if (msg.size() < size || (msg.size() > size && msg.size() < v3_query_size) ||
      std::to_integer<std::uint8_t>(msg[0]) != membership_query || checksum(msg) != 0)
    return std::nullopt;
  query q;
  const auto code = std::to_integer<std::uint8_t>(msg[1]);
  q.group = {load_be32(msg.data() + 4)};
  if (!q.group.is_any() && !q.group.is_multicast())
    return std::nullopt;
  if (msg.size() == size) {
    q.ver = code == 0 ? version::v1 : version::v2;
    q.max_response_ds = code == 0 ? 100 : code;
    if (q.ver == version::v1)
      q.group = {}; // an IGMPv1 query is always general (RFC 1112 appendix I)
    return q;
  }
  q.ver = version::v3;
  q.max_response_ds = decode_time_code(code);
  q.qrv = std::to_integer<std::uint8_t>(msg[8]) & 0x7u;
  q.qqi_s = decode_time_code(std::to_integer<std::uint8_t>(msg[9]));
  const std::size_t n = load_be16(msg.data() + 10);
  if (msg.size() < v3_query_size + 4 * n)
    return std::nullopt; // sources past the end
  if (!q.group.is_any())
    q.sources = msg.subspan(v3_query_size, 4 * n);
  return q;
}

inline void write(std::span<std::byte> out, std::uint8_t type, io::ipv4_address group) noexcept {
  out[0] = std::byte{type};
  out[1] = std::byte{0};
  store_be16(out.data() + 2, 0);
  store_be32(out.data() + 4, group.value);
  store_be16(out.data() + 2, checksum(out.first(size)));
}

inline std::size_t write_report_header(std::span<std::byte> out, std::uint16_t records) noexcept {
  out[0] = std::byte{v3_report};
  out[1] = std::byte{0};
  store_be16(out.data() + 2, 0);
  store_be16(out.data() + 4, 0);
  store_be16(out.data() + 6, records);
  return 8;
}

inline std::size_t write_record(std::byte* out, std::uint8_t record_type, io::ipv4_address group,
                                std::span<const io::ipv4_address> sources) noexcept {
  out[0] = std::byte{record_type};
  out[1] = std::byte{0};
  store_be16(out + 2, static_cast<std::uint16_t>(sources.size()));
  store_be32(out + 4, group.value);
  for (std::size_t i = 0; i < sources.size(); ++i)
    store_be32(out + record_size + 4 * i, sources[i].value);
  return record_size + 4 * sources.size();
}

inline void finish_report(std::span<std::byte> report) noexcept {
  store_be16(report.data() + 2, 0);
  store_be16(report.data() + 2, checksum(report));
}

} // namespace vtr::ip::igmp
