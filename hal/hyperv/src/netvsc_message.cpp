// NVSP and RNDIS messages: written field by field, and parsed from private copies.
#include <algorithm>
#include <cstring>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/netvsc_message.hpp>

namespace vtr::hyperv {

namespace {

// RNDIS counts an information buffer's offset from the request id, and a packet's offsets
// from its first offset field: both are the message's third word.
constexpr std::uint32_t offset_base = 8;
constexpr std::uint32_t request_header_bytes = 28; // QUERY and SET, before their value

template <std::size_t N>
std::size_t put(std::span<std::byte> out, const std::array<std::uint32_t, N>& words) noexcept {
  VTR_ASSERT(sizeof words <= out.size());
  std::memcpy(out.data(), words.data(), sizeof words);
  return sizeof words;
}

constexpr std::uint32_t number(rndis_type type) noexcept {
  return static_cast<std::uint32_t>(type);
}

// Word `index` of a message long enough to have it.
std::uint32_t word(std::span<const std::byte> message, std::size_t index) noexcept {
  std::uint32_t value = 0;
  std::memcpy(&value, message.data() + 4 * index, sizeof value);
  return value;
}

constexpr std::uint32_t tag_information = 6; // the per-packet information type of an 802.1Q tag

// Its value has the priority in the low bits and the VLAN id above, the other way round from
// the tag control field.
constexpr std::uint32_t information_of(std::uint16_t tag) noexcept {
  return tag >> 13u | (tag >> 12u & 1u) << 3 | (tag & 0xfffu) << 4;
}
constexpr std::uint16_t tag_of(std::uint32_t information) noexcept {
  return static_cast<std::uint16_t>((information & 7u) << 13 | (information >> 3 & 1u) << 12 |
                                    (information >> 4 & 0xfffu));
}

// The tag in a packet's information entries, which end at the first that cannot be one: an
// entry's size is what leads to the next.
std::optional<std::uint16_t> find_tag(std::span<const std::byte> entries) noexcept {
  constexpr std::uint32_t entry_header_bytes = 12;
  while (entries.size() >= entry_header_bytes) {
    const std::uint32_t size = word(entries, 0), type = word(entries, 1), at = word(entries, 2);
    if (size < entry_header_bytes || size > entries.size() || size % 4 != 0 || at > size)
      return std::nullopt;
    if (type == tag_information && size - at >= 4)
      return tag_of(word(entries.subspan(at), 0));
    entries = entries.subspan(size);
  }
  return std::nullopt;
}

} // namespace

nvsp_message read_nvsp(std::span<const std::byte> payload) noexcept {
  nvsp_message out;
  if (!payload.empty())
    std::memcpy(out.words.data(), payload.data(), std::min(payload.size(), sizeof out.words));
  return out;
}

std::size_t write_rndis_initialize(std::span<std::byte> out, std::uint32_t request_id,
                                   std::uint32_t max_transfer) noexcept {
  return put(out, std::array<std::uint32_t, 6>{number(rndis_type::initialize), 24, request_id, 1, 0,
                                               max_transfer});
}

std::size_t write_rndis_halt(std::span<std::byte> out, std::uint32_t request_id) noexcept {
  return put(out, std::array<std::uint32_t, 3>{number(rndis_type::halt), 12, request_id});
}

// The offset of the value is that of the message's end, though there is none and 2.2.4 has 0
// for that: Hyper-V's switch refuses 0 (decision 0202).
std::size_t write_rndis_query(std::span<std::byte> out, std::uint32_t request_id,
                              rndis_object object) noexcept {
  return put(out, std::array<std::uint32_t, 7>{number(rndis_type::query), request_header_bytes,
                                               request_id, static_cast<std::uint32_t>(object), 0,
                                               request_header_bytes - offset_base, 0});
}

std::size_t write_rndis_set(std::span<std::byte> out, std::uint32_t request_id, rndis_object object,
                            std::span<const std::byte> value) noexcept {
  const auto bytes = static_cast<std::uint32_t>(value.size());
  const std::size_t header =
      put(out, std::array<std::uint32_t, 7>{number(rndis_type::set), request_header_bytes + bytes,
                                            request_id, static_cast<std::uint32_t>(object), bytes,
                                            request_header_bytes - offset_base, 0});
  VTR_ASSERT(value.size() <= out.size() - header);
  std::memcpy(out.data() + header, value.data(), value.size());
  return header + value.size();
}

std::size_t write_rndis_keepalive(std::span<std::byte> out, std::uint32_t request_id) noexcept {
  return put(out, std::array<std::uint32_t, 3>{number(rndis_type::keepalive), 12, request_id});
}

std::size_t write_rndis_keepalive_complete(std::span<std::byte> out,
                                           std::uint32_t request_id) noexcept {
  return put(out, std::array<std::uint32_t, 4>{number(rndis_type::keepalive_complete), 16,
                                               request_id, rndis_success});
}

std::size_t write_rndis_packet(std::span<std::byte> out, std::uint32_t frame_bytes,
                               std::optional<std::uint16_t> tag) noexcept {
  const auto information = static_cast<std::uint32_t>(tag ? rndis_tag_bytes : 0);
  const auto header = static_cast<std::uint32_t>(rndis_packet_bytes) + information;
  std::array<std::uint32_t, 11> words{number(rndis_type::packet), header + frame_bytes,
                                      header - offset_base, frame_bytes};
  if (tag) {
    words[7] = rndis_packet_bytes - offset_base;
    words[8] = information;
  }
  put(out, words);
  if (tag)
    put(out.subspan(rndis_packet_bytes),
        std::array<std::uint32_t, 4>{information, tag_information, 12, information_of(*tag)});
  return header;
}

offloads_off::offloads_off(nvsp_version version) noexcept {
  // An NDIS object: its type, revision and length, then a byte for each offload, 1 being off
  // and 0 as it was. The last bytes came with later revisions.
  constexpr std::byte off{1}, unchanged{0};
  const bool later = version >= nvsp_version::v5;
  size = later ? 28 : 22;
  bytes[0] = std::byte{0x80};
  bytes[1] = std::byte{later ? std::uint8_t{3} : std::uint8_t{2}};
  bytes[2] = static_cast<std::byte>(size);
  for (std::size_t i = 4; i <= 9; ++i)
    bytes[i] = off;            // IPv4, TCP and UDP checksums, and the first segmentation offload
  bytes[10] = unchanged;       // IPsec
  bytes[11] = bytes[12] = off; // the second segmentation offload
  if (later)
    bytes[22] = bytes[23] = off; // coalescing of received segments
}

std::optional<rndis_frame> parse_rndis_packet(std::span<const std::byte> head,
                                              std::uint32_t message_bytes) noexcept {
  if (message_bytes < rndis_packet_bytes || head.size() < rndis_packet_bytes ||
      head.size() < std::min<std::size_t>(message_bytes, rndis_head_bytes) ||
      word(head, 0) != number(rndis_type::packet))
    return std::nullopt;
  if ((word(head, 9) | word(head, 10)) != 0) // reserved: 2.2.14 calls anything else an error
    return std::nullopt;
  // What the offsets and lengths, which are 32 bits of the host's choice, may reach.
  const std::uint32_t room = message_bytes - offset_base;
  const std::uint32_t data_at = word(head, 2), data_bytes = word(head, 3);
  constexpr std::uint32_t header_end = rndis_packet_bytes - offset_base;
  if (data_at < header_end || data_at > room || data_bytes == 0 || data_bytes > room - data_at)
    return std::nullopt;
  rndis_frame out{.offset = data_at + offset_base, .bytes = data_bytes};
  const std::uint32_t entries_at = word(head, 7), entries_bytes = word(head, 8);
  if (entries_bytes != 0) {
    const auto copied = static_cast<std::uint32_t>(head.size()) - offset_base;
    if (entries_at < header_end || entries_at > copied || entries_at % 4 != 0 ||
        entries_bytes > copied - entries_at)
      return std::nullopt;
    out.tag = find_tag(head.subspan(entries_at + offset_base, entries_bytes));
  }
  return out;
}

std::optional<rndis_control> parse_rndis_control(std::span<const std::byte> message) noexcept {
  if (message.size() < 8)
    return std::nullopt;
  rndis_control out{.type = static_cast<rndis_type>(word(message, 0))};
  const auto words_there = message.size() / 4;
  switch (out.type) {
  case rndis_type::keepalive:
    if (words_there < 3)
      return std::nullopt;
    out.request_id = word(message, 2);
    return out;
  case rndis_type::indicate_status:
    if (words_there < 5)
      return std::nullopt;
    out.status = word(message, 2);
    return out;
  case rndis_type::set_complete:
  case rndis_type::keepalive_complete:
  case rndis_type::initialize_complete:
  case rndis_type::query_complete:
    if (words_there < 4)
      return std::nullopt;
    out.request_id = word(message, 2);
    out.status = word(message, 3);
    break;
  default:
    return out;
  }
  if (out.status != rndis_success || out.type == rndis_type::set_complete ||
      out.type == rndis_type::keepalive_complete)
    return out;
  if (out.type == rndis_type::initialize_complete) {
    if (words_there < 13)
      return std::nullopt;
    // The version, the medium, the packets it takes at once, and the two reserved words. Not
    // the flags: hosts send 1, for "connectionless", where 2.2.9 has 0x10 (decision 0202).
    out.conforms = word(message, 4) == 1 && word(message, 5) == 0 && word(message, 7) == 0 &&
                   word(message, 8) != 0 && word(message, 11) == 0 && word(message, 12) == 0;
    out.max_transfer = word(message, 9);
    return out;
  }
  if (words_there < 6)
    return std::nullopt;
  const std::uint32_t bytes = word(message, 4), at = word(message, 5);
  const std::size_t room = message.size() - offset_base;
  if (bytes != 0) {
    if (at < 24 - offset_base || at > room || bytes > room - at)
      return std::nullopt;
    out.value = message.subspan(at + offset_base, bytes);
  }
  return out;
}

} // namespace vtr::hyperv
