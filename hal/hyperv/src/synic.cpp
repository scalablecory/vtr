// The decoder of a SynIC message slot, whose bytes the host wrote.
#include <cstring>
#include <vtr/hyperv/synic.hpp>

namespace vtr::hyperv {

std::optional<message>
decode_message(std::span<const std::byte, message_slot_bytes> slot) noexcept {
  // HV_MESSAGE: type (4 bytes), payload size (1), flags (1), reserved (2), origin (8), payload.
  constexpr std::size_t size_at = 4, origin_at = 8, payload_at = 16;
  static_assert(payload_at + message_payload_max == message_slot_bytes);
  message out;
  std::memcpy(&out.type, slot.data(), sizeof out.type);
  out.payload_size = std::to_integer<std::uint32_t>(slot[size_at]);
  if (out.type == 0 || out.payload_size > message_payload_max)
    return std::nullopt;
  std::memcpy(&out.origin, slot.data() + origin_at, sizeof out.origin);
  std::memcpy(out.bytes, slot.data() + payload_at, out.payload_size);
  return out;
}

} // namespace vtr::hyperv
