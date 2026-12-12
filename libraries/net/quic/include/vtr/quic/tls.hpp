// The interface between a QUIC connection and a TLS 1.3 handshake (RFC 9001 4.1;
// decision 0063). QUIC carries the handshake messages in CRYPTO frames at each encryption
// level instead of in TLS records, takes the traffic secrets TLS derives to make its own
// packet keys, and carries its transport parameters in TLS's quic_transport_parameters
// extension (0x39, RFC 9001 8.2).
//
// tls_session is the handshake; handshake_sink is the connection, which the session
// calls back during start() and provide():
//   - write_handshake(level, bytes): handshake bytes to send at `level`, in order.
//   - set_write_secret / set_read_secret(level, suite, secret): the traffic secret of a
//     level for one direction, when TLS derives it (the connection makes the QUIC keys).
//     The Initial secrets are QUIC's own (RFC 9001 5.2): a session never sets them.
// A session reports failure as the TLS alert it would have sent; the connection closes
// with CRYPTO_ERROR (0x100 + alert). Neither side owns the other: the composition makes
// both and the connection keeps a reference to the session.
//
// Both interfaces have protected non-virtual destructors: they are never deleted through
// the interface, so there is no deleting destructor (and no operator delete) to link.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/quic/types.hpp>

namespace vtr::quic {

// The outcome of a session call: 0 is success, otherwise the TLS alert (RFC 8446 6), or
// PROTOCOL_VIOLATION for what RFC 9001 names so (4.1.3: handshake bytes at a level TLS has
// left; 8.4: a ClientHello in middlebox compatibility mode).
struct tls_status {
  std::uint8_t alert = 0;
  bool failed = false;
  bool violation = false;
  [[nodiscard]] static constexpr tls_status ok() noexcept { return {}; }
  [[nodiscard]] static constexpr tls_status fail(std::uint8_t a) noexcept { return {a, true}; }
  [[nodiscard]] static constexpr tls_status protocol_violation() noexcept {
    return {0, true, true};
  }
  explicit constexpr operator bool() const noexcept { return !failed; }
  // The connection's error for a failure: CRYPTO_ERROR (0x100 + alert, RFC 9001 4.8) or
  // PROTOCOL_VIOLATION.
  [[nodiscard]] constexpr transport_error error() const noexcept {
    return violation ? transport_error::protocol_violation : crypto_alert(alert);
  }
};

// TLS alerts QUIC itself raises.
inline constexpr std::uint8_t alert_internal_error = 80;
inline constexpr std::uint8_t alert_missing_extension = 109;
inline constexpr std::uint8_t alert_unexpected_message = 10;

class handshake_sink {
public:
  // False when the bytes do not fit the level's send buffer (the session then fails the
  // handshake with internal_error).
  [[nodiscard]] virtual bool write_handshake(level l, std::span<const std::byte> data) noexcept = 0;
  // False when the suite is not one QUIC offers or the secret's length is wrong.
  [[nodiscard]] virtual bool set_write_secret(level l, cipher_suite s,
                                              std::span<const std::byte> secret) noexcept = 0;
  [[nodiscard]] virtual bool set_read_secret(level l, cipher_suite s,
                                             std::span<const std::byte> secret) noexcept = 0;

protected:
  ~handshake_sink() = default;
};

class tls_session {
public:
  // Our transport parameters, encoded, for the extension. Called once, before start()
  // or the first provide(); the bytes stay valid for the session's life.
  virtual void set_transport_parameters(std::span<const std::byte> encoded) noexcept = 0;
  // Client: writes the ClientHello (through the sink). Server: nothing to do yet.
  [[nodiscard]] virtual tls_status start(handshake_sink& sink) noexcept = 0;
  // CRYPTO data received at `l`, in order and without gaps (the connection reassembles).
  [[nodiscard]] virtual tls_status provide(level l, std::span<const std::byte> data,
                                           handshake_sink& sink) noexcept = 0;
  // The peer's transport parameters (the extension's body), once its handshake message
  // carrying them has been processed; empty before. A peer that never sends them fails
  // the handshake with missing_extension (RFC 9001 8.2).
  [[nodiscard]] virtual std::span<const std::byte> peer_transport_parameters() const noexcept = 0;
  // True once the handshake is complete (RFC 9001 4.1.1): the Finished messages are sent
  // and verified.
  [[nodiscard]] virtual bool complete() const noexcept = 0;

protected:
  ~tls_session() = default;
};

} // namespace vtr::quic
