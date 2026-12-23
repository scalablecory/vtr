// The TLS 1.3 handshake for QUIC (RFC 9001), selected by a provider wrapped in
// with_quic<P> (provider.hpp); a provider without it compiles none of this.
//
// A QUIC client or server uses the same state machines (client.hpp, server.hpp) without
// the record layer (RFC 9001 4): handshake messages are handed to a quic_handler with the
// encryption level they belong to, and received ones come in through provide(level,
// bytes); the traffic secrets go to the handler as TLS derives them, and QUIC makes its
// own packet keys from them (4.1.4, 5.1). The Initial level's secrets are QUIC's own.
//
// What changes in QUIC mode:
//   - no records, no alerts on the wire: a failure is the alert QUIC sends as CRYPTO_ERROR
//     (0x100 + alert, 4.8); protocol_violation() says when QUIC's PROTOCOL_VIOLATION is
//     the error instead.
//   - middlebox compatibility mode is never used (8.4): no legacy_session_id, no
//     change_cipher_spec. A server refuses a ClientHello with a legacy_session_id
//     (PROTOCOL_VIOLATION, 8.4's SHOULD).
//   - the quic_transport_parameters extension (0x39, 8.2) carries the parameters set with
//     set_quic(): in the ClientHello and in EncryptedExtensions. A peer's is passed to the
//     handler; its absence is missing_extension.
//   - ALPN is required (8.1): a client must list protocols, and a handshake that
//     negotiates none fails with no_application_protocol on either side.
//   - a received KeyUpdate is unexpected_message (6: QUIC updates its own keys) at every
//     level, the one below included; none is sent. No EndOfEarlyData (8.3): 0-RTT is never
//     offered nor accepted.
//   - other handshake bytes at a level other than the one TLS reads at are
//     unexpected_message; at an earlier one, or left unread when TLS moves to the next
//     level, they are PROTOCOL_VIOLATION (4.1.3).
//
// And, when QUIC is not the transport, a ClientHello carrying quic_transport_parameters
// is unsupported_extension (8.2), as any extension the client may not send.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace vtr::tls {

enum class quic_level : std::uint8_t { initial = 0, handshake = 1, application = 2 };

// What a QUIC connection gives the handshake; called during start() and provide().
class quic_handler {
public:
  // A whole handshake message to send at `level`. False: it does not fit (the handshake
  // fails with internal_error).
  [[nodiscard]] virtual bool handshake_data(quic_level level,
                                            std::span<const std::byte> message) noexcept = 0;
  // The traffic secret of `level` for one direction (`write`: ours), for the negotiated
  // suite (its code point). False: not usable (internal_error).
  [[nodiscard]] virtual bool secret(quic_level level, bool write, std::uint16_t suite,
                                    std::span<const std::byte> secret) noexcept = 0;
  // The peer's quic_transport_parameters, the extension's body (a view of the message,
  // valid during the call). False: they cannot be kept (internal_error).
  [[nodiscard]] virtual bool peer_parameters(std::span<const std::byte> body) noexcept = 0;
  // Client: a NewSessionTicket's bytes (client::ticket() is its session), valid during
  // the call.
  virtual void ticket(std::span<const std::byte> bytes) noexcept { (void)bytes; }

protected:
  ~quic_handler() = default;
};

} // namespace vtr::tls
