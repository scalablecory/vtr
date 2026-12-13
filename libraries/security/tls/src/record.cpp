#include <cstring>
#include <vtr/tls/record.hpp>

namespace vtr::tls {

namespace {

constexpr bool known_type(std::byte t) noexcept {
  return t == std::byte{20} || t == std::byte{21} || t == std::byte{22} || t == std::byte{23};
}

std::size_t body_length(std::span<const std::byte> rec) noexcept {
  return (std::size_t(rec[3]) << 8) | std::size_t(rec[4]);
}

// A whole record as frame_record measured it: the header's length matches the bytes.
bool whole(std::span<const std::byte> rec) noexcept {
  return rec.size() >= record_header_size && rec.size() == record_header_size + body_length(rec);
}

// The compatibility change_cipher_spec (RFC 8446 5): one byte 0x01, unprotected, inside
// the window the caller allows; dropped. Anything else is unexpected_message.
result<record> change_cipher_spec(std::span<std::byte> body, const receive_rules& rules) noexcept {
  if (rules.ccs_allowed && body.size() == 1 && body[0] == std::byte{1})
    return record{content_type::change_cipher_spec, {}, true};
  return std::unexpected(alert::unexpected_message);
}

} // namespace

result<record_frame> frame_record(std::span<const std::byte> in) noexcept {
  record_frame f;
  if (in.size() < record_header_size)
    return f;
  if (!known_type(in[0]))
    return std::unexpected(alert::unexpected_message);
  f.header.type = static_cast<content_type>(in[0]);
  f.header.version = static_cast<std::uint16_t>((std::uint16_t(in[1]) << 8) | std::uint16_t(in[2]));
  const std::size_t length = body_length(in);
  f.header.length = static_cast<std::uint16_t>(length);
  // Only application_data can be protected; every other type is a TLSPlaintext.
  const std::size_t limit =
      f.header.type == content_type::application_data ? max_ciphertext : max_plaintext;
  if (length > limit)
    return std::unexpected(alert::record_overflow);
  if (in.size() >= record_header_size + length)
    f.size = record_header_size + length;
  return f;
}

result<record> open_plaintext(std::span<std::byte> rec, receive_rules& rules) noexcept {
  if (!whole(rec))
    return std::unexpected(alert::internal_error); // not what frame_record measured
  const auto body = rec.subspan(record_header_size);
  switch (static_cast<content_type>(rec[0])) {
  case content_type::handshake:
    if (body.size() > max_plaintext)
      return std::unexpected(alert::record_overflow);
    if (body.empty()) // RFC 8446 5.1: no zero-length handshake fragments
      return std::unexpected(alert::unexpected_message);
    return record{content_type::handshake, body, false};
  case content_type::alert:
    if (body.size() > max_plaintext)
      return std::unexpected(alert::record_overflow);
    if (body.empty()) // RFC 8446 5.1, 5.4: no zero-length alert records
      return std::unexpected(alert::unexpected_message);
    if (body.size() != 2) // exactly one alert per record, never fragmented
      return std::unexpected(alert::decode_error);
    return record{content_type::alert, body, false};
  case content_type::change_cipher_spec:
    return change_cipher_spec(body, rules);
  case content_type::application_data:
    // No read key: only early data being skipped after a HelloRetryRequest (4.2.10).
    if (rules.early_data_skip != 0 && body.size() <= rules.early_data_skip) {
      rules.early_data_skip -= static_cast<std::uint32_t>(body.size());
      return record{content_type::application_data, {}, true};
    }
    return std::unexpected(alert::unexpected_message);
  default:
    return std::unexpected(alert::unexpected_message);
  }
}

result<std::size_t> write_plaintext_record(content_type type, std::span<const std::byte> content,
                                           std::span<std::byte> out,
                                           std::uint16_t version) noexcept {
  const std::size_t total = record_header_size + content.size();
  if (content.empty() || content.size() > max_plaintext || out.size() < total ||
      type == content_type::invalid || type == content_type::application_data)
    return std::unexpected(alert::internal_error);
  std::memmove(out.data() + record_header_size, content.data(), content.size());
  out[0] = static_cast<std::byte>(type);
  out[1] = static_cast<std::byte>(version >> 8);
  out[2] = static_cast<std::byte>(version);
  out[3] = static_cast<std::byte>(content.size() >> 8);
  out[4] = static_cast<std::byte>(content.size());
  return total;
}

namespace detail {

result<record> classify_protected(std::span<std::byte> rec, receive_rules& rules) noexcept {
  if (!whole(rec))
    return std::unexpected(alert::internal_error);
  const auto body = rec.subspan(record_header_size);
  switch (static_cast<content_type>(rec[0])) {
  case content_type::application_data:
    if (body.size() > max_ciphertext)
      return std::unexpected(alert::record_overflow);
    return record{content_type::application_data, body, false};
  case content_type::change_cipher_spec:
    return change_cipher_spec(body, rules);
  case content_type::alert:
    if (rules.plain_alert_allowed) // the peer has not switched to its keys yet
      return open_plaintext(rec, rules);
    return std::unexpected(alert::unexpected_message);
  default: // an unprotected handshake or alert once keys are in use, or an unknown type
    return std::unexpected(alert::unexpected_message);
  }
}

result<record> parse_inner(std::span<std::byte> inner) noexcept {
  if (inner.size() > max_inner_plaintext)
    return std::unexpected(alert::record_overflow);
  // The content type is the last non-zero byte; zeros after it are padding (5.4).
  std::size_t n = inner.size();
  while (n != 0 && inner[n - 1] == std::byte{0})
    --n;
  if (n == 0)
    return std::unexpected(alert::unexpected_message);
  const auto type = static_cast<content_type>(inner[n - 1]);
  const auto content = inner.first(n - 1);
  switch (type) {
  case content_type::handshake:
    if (content.empty())
      return std::unexpected(alert::unexpected_message);
    return record{type, content, false};
  case content_type::alert:
    if (content.empty()) // 5.4: a zero-length alert content is unexpected_message
      return std::unexpected(alert::unexpected_message);
    if (content.size() != 2)
      return std::unexpected(alert::decode_error);
    return record{type, content, false};
  case content_type::application_data:
    return record{type, content, false};
  default: // a protected change_cipher_spec, or an unknown type
    return std::unexpected(alert::unexpected_message);
  }
}

} // namespace detail

} // namespace vtr::tls
