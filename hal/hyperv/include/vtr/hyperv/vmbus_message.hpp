// VMBus channel messages: what a guest and its host say to each other through the SynIC to
// agree on a version, offer channels, share memory and open rings. No specification covers
// them; decisions 0200 and 0201 name the sources and what each was read for.
//
// The host's messages are untrusted. decode_channel_message takes a private copy (what
// basic_synic::take returns), checks its length for its type and its ids for their range,
// and gives values; whether an id is one the guest knows is `vmbus`'s to check.
// Little-endian throughout, as are the only machines with a VMBus.
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace vtr::hyperv {

static_assert(std::endian::native == std::endian::little);

// A device class or instance identifier, in the byte order of the wire: the first three
// groups of the text form are little-endian numbers.
struct guid {
  std::array<std::uint8_t, 16> bytes{};
  friend constexpr bool operator==(const guid&, const guid&) = default;
};

namespace detail {
void text_is_not_a_guid(); // not constexpr and not defined: parse_guid's compile error
}

// "525074dc-8985-46e2-8057-a307dc18a502". Anything else fails to compile.
consteval guid parse_guid(std::string_view text) {
  // Where each wire byte's two digits are in the text.
  constexpr std::array<std::uint8_t, 16> digits_at = {6,  4,  2,  0,  11, 9,  16, 14,
                                                      19, 21, 24, 26, 28, 30, 32, 34};
  const auto digit = [](char c) -> unsigned {
    if (c >= '0' && c <= '9')
      return static_cast<unsigned>(c - '0');
    if (c >= 'a' && c <= 'f')
      return static_cast<unsigned>(c - 'a') + 10;
    if (c >= 'A' && c <= 'F')
      return static_cast<unsigned>(c - 'A') + 10;
    detail::text_is_not_a_guid();
    return 0;
  };
  if (text.size() != 36 || text[8] != '-' || text[13] != '-' || text[18] != '-' || text[23] != '-')
    detail::text_is_not_a_guid();
  guid out;
  for (std::size_t i = 0; i < 16; ++i)
    out.bytes[i] =
        static_cast<std::uint8_t>(digit(text[digits_at[i]]) << 4 | digit(text[digits_at[i] + 1u]));
  return out;
}

// A protocol version: major << 16 | minor.
enum class vmbus_version : std::uint32_t {
  v4_0 = 0x0004'0000,
  v4_1 = 0x0004'0001,
  v5_0 = 0x0005'0000,
  v5_1 = 0x0005'0001,
  v5_2 = 0x0005'0002,
  v5_3 = 0x0005'0003,
  v6_0 = 0x0006'0000,
};
// What `vmbus` proposes unless told otherwise, newest first. Older ones need an interrupt
// page shared by all channels, which this library does not have.
inline constexpr std::array vmbus_versions = {
    vmbus_version::v6_0, vmbus_version::v5_3, vmbus_version::v5_2, vmbus_version::v5_1,
    vmbus_version::v5_0, vmbus_version::v4_1, vmbus_version::v4_0};

// The SynIC interrupt source, message type and connections VMBus uses. From 5.0 the first
// message has a connection of its own and its answer names the one for the rest.
inline constexpr unsigned vmbus_source = 2;
inline constexpr std::uint32_t vmbus_message_type = 1;
inline constexpr std::uint32_t vmbus_connection = 1, vmbus_contact_connection = 4;

// A channel's id (its "relid") is also its event flag, so it is less than a source's flags;
// flag 0 is no channel's.
inline constexpr std::uint32_t relid_max = 2047;

inline constexpr std::size_t shared_page_bytes = 4096;
inline constexpr std::size_t open_user_bytes = 120;

// What a channel message says, in both directions; the ones between are not used here.
enum class channel_message_type : std::uint32_t {
  offer = 1,
  rescind = 2,
  request_offers = 3,
  offers_delivered = 4,
  open = 5,
  open_result = 6,
  close = 7,
  gpadl_header = 8,
  gpadl_body = 9,
  gpadl_created = 10,
  gpadl_teardown = 11,
  gpadl_torndown = 12,
  relid_released = 13,
  initiate_contact = 14,
  version_response = 15,
  unload = 16,
  unload_response = 17,
};

// A channel the host offers.
struct channel_offer {
  guid type;                    // the device class
  guid instance;                // this device
  std::uint32_t relid = 0;      // 1 to relid_max
  std::uint32_t connection = 0; // where the guest signals the host
  std::uint16_t flags = 0;
  std::uint16_t mmio_megabytes = 0;              // address space the device wants
  std::uint16_t subchannel = 0;                  // 0: a device's first channel
  std::array<std::byte, open_user_bytes> user{}; // the device class's own
  // Which offer this is: unique for a `vmbus`, which sets it, where relids are used again.
  std::uint32_t serial = 0;
};

// A message from the host. The fields its type does not have are 0.
struct host_message {
  channel_message_type type{};
  std::uint32_t relid = 0;
  std::uint32_t gpadl = 0;
  std::uint32_t open_id = 0;
  std::uint32_t status = 0;                // 0: success
  bool supported = false;                  // the version proposed
  std::uint8_t contact_state = 0;          // with `supported`: 0, or why there is no connection
  std::optional<std::uint32_t> connection; // for the guest's later messages (from 5.0)
  channel_offer offer;
};

// Empty for a payload too short for its type, an id out of range, or a type only a guest
// sends or this library never asks for.
[[nodiscard]] std::optional<host_message>
decode_channel_message(std::span<const std::byte> payload) noexcept;

// A message to the host, laid out as sent.
struct channel_message_header {
  channel_message_type type{};
  std::uint32_t padding = 0;
};

// Proposes a version, and starts the connection if the host speaks it.
struct initiate_contact_message {
  channel_message_header header{channel_message_type::initiate_contact, 0};
  vmbus_version version{};
  std::uint32_t target_vp = 0;
  std::uint8_t source = 0; // these four from 5.0; before, half of an unused address
  std::uint8_t trust_level = 0;
  std::uint16_t padding = 0;
  std::uint32_t features = 0;
  std::uint64_t monitor_pages[2] = {}; // none: every signal is a hypercall
};
static_assert(sizeof(initiate_contact_message) == 40);

// Opens a channel on a pair of rings shared as one GPADL.
struct open_message {
  channel_message_header header{channel_message_type::open, 0};
  std::uint32_t relid = 0;
  std::uint32_t open_id = 0;
  std::uint32_t gpadl = 0;
  std::uint32_t target_vp = 0;
  std::uint32_t in_ring_page = 0; // where the host-to-guest ring starts in the GPADL
  std::array<std::byte, open_user_bytes> user{};
};
static_assert(sizeof(open_message) == 148);

// CLOSE and RELID_RELEASED.
struct relid_message {
  channel_message_header header;
  std::uint32_t relid = 0;
};
static_assert(sizeof(relid_message) == 12);

// Asks for shared memory back; it is the guest's once the host answers.
struct gpadl_teardown_message {
  channel_message_header header{channel_message_type::gpadl_teardown, 0};
  std::uint32_t relid = 0;
  std::uint32_t gpadl = 0;
};
static_assert(sizeof(gpadl_teardown_message) == 16);

// Shares one range of whole pages: a header, then as many bodies as the rest of the page
// numbers need.
struct gpadl_header_message {
  static constexpr std::size_t pages_max = 26;
  channel_message_header header{channel_message_type::gpadl_header, 0};
  std::uint32_t relid = 0;
  std::uint32_t gpadl = 0;
  std::uint16_t range_bytes = 0; // of the range below with all its page numbers
  std::uint16_t range_count = 1;
  std::uint32_t byte_count = 0;
  std::uint32_t byte_offset = 0;
  std::uint32_t pages[2 * pages_max] = {}; // 64-bit numbers on a 4-byte boundary
};
static_assert(sizeof(gpadl_header_message) == 28 + 8 * gpadl_header_message::pages_max);

// More page numbers of the GPADL whose header was last sent.
struct gpadl_body_message {
  static constexpr std::size_t pages_max = 28;
  channel_message_header header{channel_message_type::gpadl_body, 0};
  std::uint32_t number = 0;
  std::uint32_t gpadl = 0;
  std::uint64_t pages[pages_max] = {};
};
static_assert(sizeof(gpadl_body_message) == 240);

// The most pages one GPADL can describe: the range's length is 16 bits, in bytes.
inline constexpr std::size_t gpadl_pages_max = (0xffff - 8) / 8;

} // namespace vtr::hyperv
