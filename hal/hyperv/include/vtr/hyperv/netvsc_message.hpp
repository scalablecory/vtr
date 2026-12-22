// What a guest and the host's virtual switch say to each other about a network adapter: NVSP
// messages, which are payloads of VMBus packets, and the RNDIS messages they point to, which
// carry frames and the adapter's control requests. netvsc.hpp is the driver.
//
// RNDIS is specified ([MS-RNDIS] v20140501; section numbers below are its). NVSP is not:
// decision 0202 names the sources and what each was read for.
//
// The host's messages are untrusted. The parsers take a private copy, check every length and
// offset against it, and give values. Little-endian throughout.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/hyperv/vmbus_message.hpp>

namespace vtr::hyperv {

// The device class of a network adapter's channel.
inline constexpr guid network_class = parse_guid("f8615163-df3e-46c5-913f-f2d2f965ed0e");

// --- NVSP ---------------------------------------------------------------------------------

// The protocol's versions, each named by the number it goes by.
enum class nvsp_version : std::uint32_t {
  v1 = 0x0'0002,
  v2 = 0x3'0002,
  v4 = 0x4'0000,
  v5 = 0x5'0000,
  v6 = 0x6'0000,
  v6_1 = 0x6'0001,
};
// What the driver proposes, newest first, one at a time.
inline constexpr std::array nvsp_versions = {nvsp_version::v6_1, nvsp_version::v6,
                                             nvsp_version::v5,   nvsp_version::v4,
                                             nvsp_version::v2,   nvsp_version::v1};

// The message types the driver sends or takes.
enum class nvsp_type : std::uint32_t {
  init = 1,
  init_complete = 2,
  ndis_version = 100,
  receive_buffer = 101,
  receive_buffer_complete = 102,
  revoke_receive_buffer = 103,
  rndis_packet = 107,
  rndis_packet_complete = 108,
  ndis_config = 125,
};
inline constexpr std::uint32_t nvsp_success = 1, nvsp_failure = 2;
inline constexpr std::uint16_t receive_buffer_id = 0xcafe;
// The section index of a packet that uses no section of a send buffer.
inline constexpr std::uint32_t no_section = 0xffff'ffff;

// Any NVSP message: its type, then up to nine words that depend on it. The guest sends all of
// it every time, as a host may leave a shorter message unanswered.
struct nvsp_message {
  std::array<std::uint32_t, 10> words{};
  [[nodiscard]] nvsp_type type() const noexcept { return static_cast<nvsp_type>(words[0]); }
};
static_assert(sizeof(nvsp_message) == 40);

// Copies a message out of a packet's payload, zeros standing for what is not there.
nvsp_message read_nvsp(std::span<const std::byte> payload) noexcept;

// --- RNDIS --------------------------------------------------------------------------------

enum class rndis_type : std::uint32_t {
  packet = 1,
  initialize = 2,
  halt = 3,
  query = 4,
  set = 5,
  indicate_status = 7,
  keepalive = 8,
  initialize_complete = 0x8000'0002,
  query_complete = 0x8000'0004,
  set_complete = 0x8000'0005,
  keepalive_complete = 0x8000'0008,
};

// The objects the driver asks for or sets.
enum class rndis_object : std::uint32_t {
  maximum_frame_size = 0x0001'0106, // the MTU: no Ethernet header
  packet_filter = 0x0001'010e,
  media_connect_status = 0x0001'0114, // 0: connected
  permanent_address = 0x0101'0101,
  offload_parameters = 0xfc01'020c,
};

// Status codes (2.2.1.2), of replies and of indications.
inline constexpr std::uint32_t rndis_success = 0, rndis_media_connect = 0x4001'000b,
                               rndis_media_disconnect = 0x4001'000c,
                               rndis_not_supported = 0xc000'00bb, rndis_invalid_data = 0xc001'0015;

// Packet filter bits: frames to this station, all multicast, and broadcast.
inline constexpr std::uint32_t filter_directed = 1, filter_all_multicast = 4, filter_broadcast = 8;

// A PACKET message (2.2.14) as sent: its header, and an 802.1Q tag's 16 bytes if there is one.
inline constexpr std::size_t rndis_packet_bytes = 44, rndis_tag_bytes = 16;
// How much of a received message is copied out to be parsed: the header and per-packet
// information of a PACKET, or a whole control message.
inline constexpr std::size_t rndis_head_bytes = 256;
// The most a control request takes: a SET of the offload parameters.
inline constexpr std::size_t rndis_request_bytes = 64;

// Each writes one message at the front of `out` and returns its length. `out` holds
// rndis_request_bytes, zeroed or not.
std::size_t write_rndis_initialize(std::span<std::byte> out, std::uint32_t request_id,
                                   std::uint32_t max_transfer) noexcept;
std::size_t write_rndis_halt(std::span<std::byte> out, std::uint32_t request_id) noexcept;
std::size_t write_rndis_query(std::span<std::byte> out, std::uint32_t request_id,
                              rndis_object object) noexcept;
std::size_t write_rndis_set(std::span<std::byte> out, std::uint32_t request_id, rndis_object object,
                            std::span<const std::byte> value) noexcept;
std::size_t write_rndis_keepalive(std::span<std::byte> out, std::uint32_t request_id) noexcept;
std::size_t write_rndis_keepalive_complete(std::span<std::byte> out,
                                           std::uint32_t request_id) noexcept;
// The header of a frame of `frame_bytes`, which follow it. `tag` is an 802.1Q tag control
// field: the frame itself then carries no tag.
std::size_t write_rndis_packet(std::span<std::byte> out, std::uint32_t frame_bytes,
                               std::optional<std::uint16_t> tag) noexcept;

// The value of offload_parameters that turns every offload off, so that the host verifies and
// computes every checksum itself. Its length and revision depend on the NVSP version.
struct offloads_off {
  std::array<std::byte, 28> bytes{};
  std::size_t size = 0;
  explicit offloads_off(nvsp_version version) noexcept;
};

// Where a received frame is, counted from the start of its message, and the 802.1Q tag control
// field the host took out of it.
struct rndis_frame {
  std::uint32_t offset = 0, bytes = 0;
  std::optional<std::uint16_t> tag = {};
};
// `head` is the first min(message_bytes, rndis_head_bytes) bytes of a PACKET message
// `message_bytes` long. Empty if it is not one, if anything it names is outside it, or if a
// reserved field is not 0, which 2.2.14 says to treat as an error. A frame may start at any
// offset, though 2.2.14 wants a multiple of 4: Hyper-V does not keep to that (decision 0202).
std::optional<rndis_frame> parse_rndis_packet(std::span<const std::byte> head,
                                              std::uint32_t message_bytes) noexcept;

// A control message from the host. `value` refers to the bytes parsed: a query's answer.
struct rndis_control {
  rndis_type type{};
  std::uint32_t request_id = 0; // of a reply or a keepalive
  std::uint32_t status = 0;     // of a reply or an indication
  std::span<const std::byte> value = {};
  std::uint32_t max_transfer = 0; // of initialize_complete
  bool conforms = false;          // initialize_complete: RNDIS 1.0 over Ethernet (2.2.9)
};
// `message` is what was copied of a message whose header is known to be sound. Empty if it is
// too short for its type, or its value is outside it. Types not named above are given as they
// are. An indication's buffer is not looked at: Hyper-V may put it outside (decision 0202).
std::optional<rndis_control> parse_rndis_control(std::span<const std::byte> message) noexcept;

} // namespace vtr::hyperv
