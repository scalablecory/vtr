// The messages by which a network adapter gets several channels and has the host spread over them
// what comes in: one of NVSP's and two objects of RNDIS. Decision 0292 has the sources.
// [MS-RNDIS] has neither object: their values are NDIS's structures for receive side scaling, in
// which an entry of the table names a channel and not a processor.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/hyperv/netvsc_message.hpp>

namespace vtr::hyperv {

// The NVSP message that asks for further channels: this type, then allocate_channels, then how
// many. The answer is the type, a status, and how many the host gives.
inline constexpr std::uint32_t nvsp_subchannels = 133, allocate_channels = 1;
// The first version that has it.
inline constexpr nvsp_version nvsp_with_subchannels = nvsp_version::v5;

// The key of the hash, and the longest table that write_spread takes.
inline constexpr std::size_t spread_key_bytes = 40, spread_entries_max = 128;
using spread_key = std::array<std::byte, spread_key_bytes>;

// What a host says that it can spread over.
struct spread_capabilities {
  std::uint32_t channels = 0; // the most, with the first one
  std::uint32_t entries = 0;  // of the longest table
};
// From the value of the answer, or its first 32 bytes. Empty if it is something else.
std::optional<spread_capabilities>
parse_spread_capabilities(std::span<const std::byte> value) noexcept;

// Each of the two writes one RNDIS message to the front of `out` and returns its length: at most
// rndis_request_bytes for the question what the host can, and spread_request_bytes for a table.
inline constexpr std::size_t spread_request_bytes =
    28 + 40 + 4 * spread_entries_max + spread_key_bytes;
std::size_t write_spread_question(std::span<std::byte> out, std::uint32_t request_id) noexcept;
// Has the host hash the addresses of every IPv4 and IPv6 packet under `key`, with the ports of
// TCP and, if `udp`, of UDP, and send it on the channel in the entry of `table` that the lowest
// bits of the hash name. The length of `table` is a power of two.
std::size_t write_spread(std::span<std::byte> out, std::uint32_t request_id, const spread_key& key,
                         std::span<const std::uint16_t> table, bool udp) noexcept;

} // namespace vtr::hyperv
