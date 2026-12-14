// TLS 1.3 alerts (RFC 8446 section 6) and the error type of the library: every refusal
// carries the alert the connection sends before it closes. In TLS 1.3 every error alert
// is fatal, so the level is implied (fatal for everything but close_notify and
// user_canceled, which are warnings). The library itself returns its refusals as values;
// `alert_domain`, `to_errc` and `raise_alert` are how a driver that throws (decision 0096,
// `tls::stream`) raises a connection's alert as a vtr failure.
#pragma once

#include <cstdint>
#include <expected>
#include <vtr/core/failure.hpp>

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

// The name of an alert as RFC 8446 6 spells it; "unknown alert" for a value outside the
// enum.
constexpr const char* alert_name(alert code) noexcept {
  switch (code) {
  case alert::close_notify:
    return "close_notify";
  case alert::unexpected_message:
    return "unexpected_message";
  case alert::bad_record_mac:
    return "bad_record_mac";
  case alert::record_overflow:
    return "record_overflow";
  case alert::handshake_failure:
    return "handshake_failure";
  case alert::bad_certificate:
    return "bad_certificate";
  case alert::unsupported_certificate:
    return "unsupported_certificate";
  case alert::certificate_revoked:
    return "certificate_revoked";
  case alert::certificate_expired:
    return "certificate_expired";
  case alert::certificate_unknown:
    return "certificate_unknown";
  case alert::illegal_parameter:
    return "illegal_parameter";
  case alert::unknown_ca:
    return "unknown_ca";
  case alert::access_denied:
    return "access_denied";
  case alert::decode_error:
    return "decode_error";
  case alert::decrypt_error:
    return "decrypt_error";
  case alert::protocol_version:
    return "protocol_version";
  case alert::insufficient_security:
    return "insufficient_security";
  case alert::internal_error:
    return "internal_error";
  case alert::inappropriate_fallback:
    return "inappropriate_fallback";
  case alert::user_canceled:
    return "user_canceled";
  case alert::missing_extension:
    return "missing_extension";
  case alert::unsupported_extension:
    return "unsupported_extension";
  case alert::unrecognized_name:
    return "unrecognized_name";
  case alert::bad_certificate_status_response:
    return "bad_certificate_status_response";
  case alert::unknown_psk_identity:
    return "unknown_psk_identity";
  case alert::certificate_required:
    return "certificate_required";
  case alert::no_application_protocol:
    return "no_application_protocol";
  }
  return "unknown alert";
}

// The alert as a failure's detail (decision 0096 item 10: a protocol failure's detail is
// its wire code): a connection that failed with an alert, sent or received, throws the kind
// its `errc` names, with the alert as the detail (`e.is(tls::alert::bad_certificate)`).
inline constexpr vtr::error_domain alert_domain{"tls alert", [](std::uint16_t detail) noexcept {
                                                  return alert_name(static_cast<alert>(detail));
                                                }};
constexpr const vtr::error_domain& domain_of(alert) noexcept { return alert_domain; }

// Each alert's class: `authentication` for a refused certificate, signature, MAC, PSK or
// access (raised as authentication_failure); `connection_aborted` for internal_error and
// the warnings, which say the connection ended for no fault in the protocol (raised as
// connection_failure); `protocol_violation` for the rest, a peer that broke the protocol or
// shares no parameters with us (raised as protocol_failure). Whichever side sent the alert,
// the class is the same: a peer's bad_certificate says it refused our certificate.
constexpr vtr::errc to_errc(alert code) noexcept {
  switch (code) {
  case alert::bad_record_mac:
  case alert::bad_certificate:
  case alert::unsupported_certificate:
  case alert::certificate_revoked:
  case alert::certificate_expired:
  case alert::certificate_unknown:
  case alert::unknown_ca:
  case alert::access_denied:
  case alert::decrypt_error:
  case alert::bad_certificate_status_response:
  case alert::unknown_psk_identity:
  case alert::certificate_required:
    return vtr::errc::authentication;
  case alert::close_notify:
  case alert::user_canceled:
  case alert::internal_error:
    return vtr::errc::connection_aborted;
  default:
    return vtr::errc::protocol_violation;
  }
}

// Throws the failure of a connection that ended with `code` (to_errc's classes).
// Throws: `authentication_failure`, `connection_failure` or `protocol_failure` as
// `to_errc(code)` says, with the code `to_errc(code)` and the detail `code`.
[[noreturn]] inline void raise_alert(alert code) {
  switch (to_errc(code)) {
  case vtr::errc::authentication:
    vtr::raise<vtr::authentication_failure>(code);
  case vtr::errc::connection_aborted:
    vtr::raise<vtr::connection_failure>(code);
  default:
    vtr::raise<vtr::protocol_failure>(code);
  }
}

} // namespace vtr::tls
