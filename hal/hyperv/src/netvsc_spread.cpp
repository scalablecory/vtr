// The bytes of netvsc_spread.hpp's messages.
#include <algorithm>
#include <bit>
#include <vtr/core/endian.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/netvsc_spread.hpp>

namespace vtr::hyperv {

namespace {

constexpr std::uint32_t capabilities_object = 0x0001'0203, parameters_object = 0x0001'0204;
// The head of an NDIS structure: its type, its revision, its length.
constexpr std::byte capabilities_type{0x88}, parameters_type{0x89}, second_revision{2};
constexpr std::uint32_t capabilities_bytes = 18, parameters_bytes = 40;
// A QUERY's or a SET's own words; the value's place is counted from the third.
constexpr std::uint32_t request_bytes = 28;

// The hash function, and what goes into it: the addresses alone, and with TCP's ports, of IPv4
// and of IPv6; then with UDP's ports.
constexpr std::uint32_t toeplitz = 0x1, plain_kinds = 0x100 | 0x200 | 0x400 | 0x1000,
                        udp_kinds = 0x4000 | 0x8000;

std::span<std::byte> write_request(std::span<std::byte> out, rndis_type type,
                                   std::uint32_t request_id, std::uint32_t object,
                                   std::uint32_t value_bytes) noexcept {
  VTR_ASSERT(out.size() >= request_bytes + value_bytes);
  store_le32(out, 0, static_cast<std::uint32_t>(type));
  store_le32(out, 4, request_bytes + value_bytes);
  store_le32(out, 8, request_id);
  store_le32(out, 12, object);
  store_le32(out, 16, value_bytes);
  store_le32(out, 20, request_bytes - 8);
  store_le32(out, 24, 0);
  return out.subspan(request_bytes, value_bytes);
}

void write_head(std::span<std::byte> value, std::byte type, std::uint32_t bytes) noexcept {
  std::ranges::fill(value.first(bytes), std::byte{0});
  value[0] = type;
  value[1] = second_revision;
  store_le16(value, 2, static_cast<std::uint16_t>(bytes));
}

} // namespace

std::optional<spread_capabilities>
parse_spread_capabilities(std::span<const std::byte> value) noexcept {
  if (value.size() < capabilities_bytes || value[0] != capabilities_type ||
      load_le16(value, 2) < capabilities_bytes)
    return std::nullopt;
  return spread_capabilities{.channels = load_le32(value, 12), .entries = load_le16(value, 16)};
}

// The question carries the head of the structure that is to come back.
std::size_t write_spread_question(std::span<std::byte> out, std::uint32_t request_id) noexcept {
  static_assert(request_bytes + capabilities_bytes <= rndis_request_bytes);
  const std::span<std::byte> value =
      write_request(out, rndis_type::query, request_id, capabilities_object, capabilities_bytes);
  write_head(value, capabilities_type, capabilities_bytes);
  return request_bytes + capabilities_bytes;
}

std::size_t write_spread(std::span<std::byte> out, std::uint32_t request_id, const spread_key& key,
                         std::span<const std::uint16_t> table, bool udp) noexcept {
  VTR_ASSERT(std::has_single_bit(table.size()) && table.size() <= spread_entries_max);
  const auto table_bytes = static_cast<std::uint32_t>(4 * table.size());
  const std::uint32_t key_at = parameters_bytes + table_bytes;
  const std::uint32_t bytes = key_at + static_cast<std::uint32_t>(spread_key_bytes);
  const std::span<std::byte> value =
      write_request(out, rndis_type::set, request_id, parameters_object, bytes);
  write_head(value, parameters_type, parameters_bytes);
  store_le32(value, 8, toeplitz | plain_kinds | (udp ? udp_kinds : 0));
  store_le16(value, 12, static_cast<std::uint16_t>(table_bytes));
  store_le32(value, 16, parameters_bytes);
  store_le16(value, 20, static_cast<std::uint16_t>(spread_key_bytes));
  store_le32(value, 24, key_at);
  for (std::size_t i = 0; i < table.size(); ++i)
    store_le32(value, parameters_bytes + 4 * i, table[i]);
  std::ranges::copy(key, value.subspan(key_at).begin());
  return request_bytes + bytes;
}

} // namespace vtr::hyperv
