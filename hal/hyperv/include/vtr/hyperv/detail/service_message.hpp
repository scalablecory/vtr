// The messages that Hyper-V's integration services have in common: the headers, and the agreement
// on versions. Microsoft's integration components' and not specified; decisions 0209 and 0265
// name the sources. Each service answers a message in place.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/core/endian.hpp>

namespace vtr::hyperv::detail {

// A message: the pipe's header (flags, and the length of the rest), then the service's
// (framework version, type, message version, length of the body, status, transaction, flags and
// two reserved bytes), then the body.
inline constexpr std::size_t length_at = 4, service_at = 8, type_at = service_at + 4,
                             body_length_at = service_at + 10, status_at = service_at + 12,
                             flags_at = service_at + 17, body_at = service_at + 20;
inline constexpr std::uint16_t negotiation = 0; // the type of the first message
inline constexpr std::byte transaction_flag{1}, response_flag{4};

// A negotiation's body: how many framework and how many message versions follow, a reserved
// word, and the versions, each a major and a minor number. The answer has one of each, or says
// that there are none.
inline constexpr std::size_t framework_count_at = body_at, message_count_at = body_at + 2,
                             versions_at = body_at + 8, version_bytes = 4;

// A version as the word it is in a message: the major number in the low half.
constexpr std::uint32_t service_version(std::uint16_t major, std::uint16_t minor) noexcept {
  return static_cast<std::uint32_t>(minor) << 16 | major;
}
inline constexpr std::uint32_t framework = service_version(3, 0);

// The message in a packet's payload, which is padded: the pipe's header has the length. Empty if
// that cannot be.
inline std::span<std::byte> service_message(std::span<std::byte> payload) noexcept {
  if (payload.size() < body_at)
    return {};
  const std::size_t length = load_le32(payload.data() + length_at);
  if (length > payload.size() - service_at || length < body_at - service_at)
    return {};
  return payload.first(service_at + length);
}

// Makes `message` the answer to itself.
inline void answer(std::span<std::byte> message, std::uint32_t status) noexcept {
  store_le32(message.data() + status_at, status);
  message[flags_at] = transaction_flag | response_flag;
}

// Whether `wanted` is among the `count` versions at `from`.
inline bool lists(std::span<const std::byte> from, std::size_t count,
                  std::uint32_t wanted) noexcept {
  for (std::size_t i = 0; i < count; ++i)
    if (load_le32(from.data() + i * version_bytes) == wanted)
      return true;
  return false;
}

// Answers a negotiation, in place: with the first of `known` that the host lists, which it returns,
// or that there is none, which is 0. Nothing for a message that cannot be one, which is left as it
// was.
inline std::optional<std::uint32_t> agree(std::span<std::byte> message,
                                          std::span<const std::uint32_t> known) noexcept {
  if (message.size() < versions_at)
    return std::nullopt;
  const std::size_t frameworks = load_le16(message.data() + framework_count_at);
  const std::size_t kinds = load_le16(message.data() + message_count_at);
  const auto offered = message.subspan(versions_at);
  // An answer has room for two.
  if (offered.size() / version_bytes < std::max<std::size_t>(frameworks + kinds, 2))
    return std::nullopt;

  std::uint32_t agreed = 0;
  if (lists(offered, frameworks, framework))
    for (const std::uint32_t each : known)
      if (agreed == 0 && lists(offered.subspan(frameworks * version_bytes), kinds, each))
        agreed = each;

  store_le16(message.data() + framework_count_at, agreed != 0 ? 1 : 0);
  store_le16(message.data() + message_count_at, agreed != 0 ? 1 : 0);
  store_le32(offered.data(), agreed != 0 ? framework : 0);
  store_le32(offered.data() + version_bytes, agreed);
  store_le16(message.data() + body_length_at,
             static_cast<std::uint16_t>(versions_at - body_at + 2 * version_bytes));
  return agreed;
}

} // namespace vtr::hyperv::detail
