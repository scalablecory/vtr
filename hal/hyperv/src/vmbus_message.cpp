// The decoder of the host's channel messages. Offsets are from the start of the payload.
#include <cstring>
#include <vtr/hyperv/vmbus_message.hpp>

namespace vtr::hyperv {

namespace {

template <class T>
T field(std::span<const std::byte> payload, std::size_t at) noexcept {
  T value;
  std::memcpy(&value, payload.data() + at, sizeof value);
  return value;
}

constexpr std::size_t body_at = sizeof(channel_message_header);

bool relid_possible(std::uint32_t relid) noexcept { return relid != 0 && relid <= relid_max; }

bool decode_offer(std::span<const std::byte> payload, host_message& out) noexcept {
  constexpr std::size_t type_at = 8, instance_at = 24, flags_at = 56, mmio_at = 58, user_at = 60,
                        subchannel_at = 180, relid_at = 184, connection_at = 192, end = 196;
  if (payload.size() < end)
    return false;
  channel_offer& offer = out.offer;
  std::memcpy(offer.type.bytes.data(), payload.data() + type_at, sizeof offer.type.bytes);
  std::memcpy(offer.instance.bytes.data(), payload.data() + instance_at,
              sizeof offer.instance.bytes);
  offer.flags = field<std::uint16_t>(payload, flags_at);
  offer.mmio_megabytes = field<std::uint16_t>(payload, mmio_at);
  std::memcpy(offer.user.data(), payload.data() + user_at, offer.user.size());
  offer.subchannel = field<std::uint16_t>(payload, subchannel_at);
  out.relid = offer.relid = field<std::uint32_t>(payload, relid_at);
  offer.connection = field<std::uint32_t>(payload, connection_at);
  return relid_possible(offer.relid);
}

bool decode_version_response(std::span<const std::byte> payload, host_message& out) noexcept {
  constexpr std::size_t supported_at = 8, state_at = 9, connection_at = 12;
  // Hosts before 5.0 may end after either of the first two bytes.
  if (payload.size() <= supported_at)
    return false;
  out.supported = field<std::uint8_t>(payload, supported_at) != 0;
  if (payload.size() > state_at)
    out.contact_state = field<std::uint8_t>(payload, state_at);
  if (payload.size() >= connection_at + 4)
    out.connection = field<std::uint32_t>(payload, connection_at);
  return true;
}

} // namespace

std::optional<host_message> decode_channel_message(std::span<const std::byte> payload) noexcept {
  std::optional<host_message> decoded;
  if (payload.size() < body_at)
    return decoded;
  host_message out;
  out.type = static_cast<channel_message_type>(field<std::uint32_t>(payload, 0));
  // The first `count` 32-bit numbers after the header.
  std::uint32_t number[3] = {};
  const auto numbers = [&](std::size_t count) noexcept {
    if (payload.size() < body_at + 4 * count)
      return false;
    std::memcpy(number, payload.data() + body_at, 4 * count);
    return true;
  };
  bool valid = false;
  switch (out.type) {
  case channel_message_type::offer:
    valid = decode_offer(payload, out);
    break;
  case channel_message_type::rescind:
    valid = numbers(1) && relid_possible(number[0]);
    out.relid = number[0];
    break;
  case channel_message_type::offers_delivered:
  case channel_message_type::unload_response:
    valid = true;
    break;
  case channel_message_type::open_result:
    valid = numbers(3) && relid_possible(number[0]);
    out.relid = number[0];
    out.open_id = number[1];
    out.status = number[2];
    break;
  case channel_message_type::gpadl_created:
    valid = numbers(3) && relid_possible(number[0]) && number[1] != 0;
    out.relid = number[0];
    out.gpadl = number[1];
    out.status = number[2];
    break;
  case channel_message_type::gpadl_torndown:
    valid = numbers(1) && number[0] != 0;
    out.gpadl = number[0];
    break;
  case channel_message_type::version_response:
    valid = decode_version_response(payload, out);
    break;
  default: // a guest's own, or one this library never asks for
    break;
  }
  if (valid)
    decoded = out;
  return decoded;
}

} // namespace vtr::hyperv
