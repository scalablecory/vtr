// TLS 1.3 alerts (RFC 8446 section 6) and the error type of the library: every refusal
// carries the alert the connection sends before it closes. In TLS 1.3 every error alert
// is fatal, so the level is implied (fatal for everything but close_notify and
// user_canceled, which are warnings).
#pragma once

#include <cstdint>
#include <expected>

namespace vtr::tls {

enum class alert : std::uint8_t {
  close_notify = 0,
  unexpected_message = 10,
  bad_record_mac = 20,
  record_overflow = 22,
  handshake_failure = 40,
  bad_certificate = 42,
  unsupported_certificate = 43,
  certificate_revoked = 44,
  certificate_expired = 45,
  certificate_unknown = 46,
  illegal_parameter = 47,
  unknown_ca = 48,
  access_denied = 49,
  decode_error = 50,
  decrypt_error = 51,
  protocol_version = 70,
  insufficient_security = 71,
  internal_error = 80,
  inappropriate_fallback = 86,
  user_canceled = 90,
  missing_extension = 109,
  unsupported_extension = 110,
  unrecognized_name = 112,
  bad_certificate_status_response = 113,
  unknown_psk_identity = 115,
  certificate_required = 116,
  no_application_protocol = 120,
};

enum class alert_level : std::uint8_t { warning = 1, fatal = 2 };

// The level an alert is sent with (RFC 8446 6: all error alerts are fatal).
constexpr alert_level level_of(alert a) noexcept {
  return a == alert::close_notify || a == alert::user_canceled ? alert_level::warning
                                                               : alert_level::fatal;
}

template <class T>
using result = std::expected<T, alert>;

} // namespace vtr::tls
