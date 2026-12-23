// The TLS 1.3 client (RFC 8446), sans-I/O over a static provider (decision 0045); the step
// interface, output sizing and closure are in connection.hpp.
//
// start() writes the ClientHello: a random and (in middlebox compatibility mode, D.4) a
// session ID from the provider's generator; the provider's suites, groups and signature
// schemes in their order; one key share, for the first group; server_name (RFC 6066) when
// the server name is a DNS name; ALPN (RFC 7301) when the caller lists protocols;
// psk_key_exchange_modes (psk_dhe_ke) when tickets are wanted; and pre_shared_key with
// one ticket (4.2.11) when `resume` holds a usable session. 0-RTT is never offered
// (decision 0045).
//
// Checks on the server's messages, with the alert for each:
//   a message other than the one the state expects                     unexpected_message
//   a second HelloRetryRequest                                          unexpected_message
//   ServerHello without supported_versions and with the downgrade
//     sentinel in its random (4.1.3)                                    illegal_parameter
//   ServerHello without supported_versions otherwise (TLS 1.2 or older) protocol_version
//   supported_versions other than TLS 1.3                               illegal_parameter
//   legacy_version other than 0x0303 (with supported_versions)          illegal_parameter
//   legacy_session_id_echo not ours                                     illegal_parameter
//   a cipher suite not offered, or not the HelloRetryRequest's          illegal_parameter
//   an extension we did not send (the HelloRetryRequest's cookie
//     excepted), early_data in EncryptedExtensions                       unsupported_extension
//   no key_share in a ServerHello                                       missing_extension
//   a key share for another group than ours; an invalid point or an
//     all-zero X25519 secret (7.4)                                      illegal_parameter
//   a HelloRetryRequest naming a group not offered or the one we sent a
//     share for, or that would change nothing (4.1.4)                   illegal_parameter
//   a selected PSK identity other than 0, or a suite whose hash is not
//     the ticket's                                                      illegal_parameter
//   an ALPN protocol not offered                                        illegal_parameter
//   a non-empty certificate_request_context in the handshake            illegal_parameter
//   a CertificateRequest without signature_algorithms                   missing_extension
//   an empty Certificate (4.4.2.4)                                      decode_error
//   certificate entry extensions (none were requested)                  unsupported_extension
//   more certificates than the authenticator takes                      certificate_unknown
//   a chain the authenticator refuses                                   its alert
//   a leaf key larger than the provider's schemes accept                unsupported_certificate
//   a CertificateVerify scheme not offered or not for CertificateVerify illegal_parameter
//   a CertificateVerify signature that does not verify                  decrypt_error
//   a Finished that does not verify                                     decrypt_error
//   a NewSessionTicket lifetime over 7 days (4.6.1)                     illegal_parameter
// The codec's own checks (handshake.hpp) and the record layer's (record.hpp) come first.
// In QUIC mode (quic.hpp): no compatibility mode, the transport parameters in the
// ClientHello, and EncryptedExtensions without quic_transport_parameters is
// missing_extension, without ALPN no_application_protocol.
//
// A server that requests a client certificate gets an empty Certificate message (4.4.2:
// the client has none, decision 0045); post-handshake authentication is not offered, so a
// later CertificateRequest is unexpected_message.
//
// Tickets: a NewSessionTicket with a lifetime is reported as event::ticket, the step's
// `data` holding the ticket's bytes (valid, like application data, until the next call);
// ticket() then holds the session (the PSK of 4.6.1, wiped when it dies). The caller copies
// the bytes and points the session's `ticket` at its copy; until it does, the session is
// not usable, so no view of a dropped record is ever offered.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <variant>
#include <vtr/tls/authenticate.hpp>
#include <vtr/tls/connection.hpp>
#include <vtr/x509/hostname.hpp>

namespace vtr::tls {

// The longest PSK a TLS 1.3 suite derives (SHA-384).
inline constexpr std::size_t max_psk = 48;
// RFC 8446 4.6.1: no ticket lives longer than 7 days.
inline constexpr std::uint32_t max_ticket_lifetime = 604800;

// What a client keeps from a NewSessionTicket to resume a session (4.6.1). The ticket's
// bytes are the caller's: copy them where `ticket` can point while the session is kept.
// A session is bound to the server name it was issued under (whose certificate was
// verified for it): the client offers it only when connecting to that name again (4.6.1).
struct session {
  std::uint16_t suite = 0;
  secret_bytes<max_psk> psk;
  std::uint8_t psk_size = 0;
  std::span<const std::byte> ticket;
  std::uint32_t age_add = 0;
  std::uint32_t lifetime = 0; // seconds
  std::uint64_t received_ms = 0;
  // Hash of the server name (detail::session_binding, ALPN empty), psk_size bytes.
  std::array<std::byte, max_psk> name_binding{};

  [[nodiscard]] session clone() const noexcept {
    session s;
    s.suite = suite;
    s.psk = psk.clone();
    s.psk_size = psk_size;
    s.ticket = ticket;
    s.age_add = age_add;
    s.lifetime = lifetime;
    s.received_ms = received_ms;
    s.name_binding = name_binding;
    return s;
  }
  // Whether the session may still be offered at `now_ms`.
  [[nodiscard]] bool usable(std::uint64_t now_ms) const noexcept {
    return !ticket.empty() && psk_size != 0 && now_ms >= received_ms &&
           now_ms - received_ms <= std::uint64_t(lifetime) * 1000;
  }
};

template <tls_provider P, authenticator A>
struct client_config {
  // The generator of the random, the session ID and the key shares. No default.
  typename P::random& random;
  // The clock tickets age by and certificates are validated at. No default.
  clock_ref clock;
  // Validates the server's chain for server_name.
  A& authenticator;
  // The server's name: sent as server_name when it is a DNS name (not for an IP literal,
  // RFC 6066 3) and checked against the certificate by the authenticator.
  std::string_view server_name = {};
  // Application protocols to offer, in preference order (RFC 7301).
  std::span<const std::string_view> alpn = {};
  // A session to resume; must stay valid until the handshake completes.
  const session* resume = nullptr;
  // Middlebox compatibility mode (D.4): a session ID and change_cipher_spec.
  bool middlebox_compat = true;
  // Send psk_key_exchange_modes, so the server may issue tickets.
  bool request_tickets = true;
  crypto::cpu_features cpu = {};
};

// The member functions' bodies are in detail/client_impl.hpp, included at the end.
template <tls_provider P, authenticator A = x509_authenticator<typename P::schemes>>
class client : public detail::core<P, client<P, A>> {
  using base = detail::core<P, client<P, A>>;
  // A client is QUIC's or a stream's, not both (with_quic<P> over it is QUIC only).
  static_assert(is_quic<P> || !has_quic_option<P>, "with_quic_option is a server's");
  friend base;
  using suites = typename P::suites;
  using groups = typename P::groups;
  using schemes = typename P::schemes;
  using base::digest_max;

public:
  using config = client_config<P, A>;

  // `storage` holds a handshake message split across records and bounds the largest the
  // client accepts (the server's Certificate is the largest: 16 KiB covers usual chains).
  client(const config& c, std::span<std::byte> storage) noexcept : base(storage, c.cpu), cfg_(c) {}

  // Writes the ClientHello into `out`; its size. internal_error when called twice, when
  // the generator fails, when server_name is neither a DNS name nor an IP literal, or when
  // `out` is too small.
  [[nodiscard]] result<std::size_t> start(std::span<std::byte> out) noexcept;

  [[nodiscard]] bool resumed() const noexcept { return psk_accepted_; }
  // The protocol the server selected (one of config.alpn), or empty.
  [[nodiscard]] std::string_view alpn() const noexcept {
    return alpn_index_ < cfg_.alpn.size() ? cfg_.alpn[alpn_index_] : std::string_view{};
  }
  [[nodiscard]] std::uint16_t key_share_group() const noexcept { return share_group_; }
  // The server's CertificateVerify scheme (0 when resumed).
  [[nodiscard]] std::uint16_t signature_scheme() const noexcept { return scheme_; }
  [[nodiscard]] bool hello_retried() const noexcept { return hello_retried_; }
  // config.resume was usable but not offered: the ClientHello with its ticket did not fit
  // start()'s `out`, so the handshake is a full one.
  [[nodiscard]] bool resumption_dropped() const noexcept { return psk_dropped_; }
  // The session of the last event::ticket, without its ticket bytes (the step's data).
  [[nodiscard]] const session& ticket() const noexcept { return ticket_; }

private:
  enum class state : std::uint8_t {
    idle,
    failed_start,
    wait_sh,
    wait_sh2,
    wait_ee,
    wait_cert_cr,
    wait_cert,
    wait_cv,
    wait_finished,
    done,
  };

  template <class... G>
  using share_of = std::variant<std::monostate, typename G::share...>;
  using share_variant = typename groups::template apply<share_of>;

  result<void> make_share(std::uint16_t code) noexcept;

  // The ClientHello (the second when `cookie` or the state says so).
  result<void> write_hello(std::span<const std::byte> cookie) noexcept;

  // Middlebox compatibility mode (D.4): never with QUIC (RFC 9001 8.4).
  [[nodiscard]] bool compat() const noexcept {
    if constexpr (is_quic<P>)
      return false;
    else
      return cfg_.middlebox_compat;
  }

  [[nodiscard]] bool sent(std::uint16_t type) const noexcept { return sent_.contains(type); }

  // --- Handshake ---------------------------------------------------------------------

  result<bool> on_handshake_message(const handshake_message& m, step& s) noexcept;

  // The version and legacy_session_id_echo of a ServerHello or HelloRetryRequest
  // (4.1.3, 4.1.4).
  result<void> check_hello_common(const server_hello& sh) const noexcept;

  result<bool> on_server_hello(const handshake_message& m) noexcept;

  template <class S>
  result<void> key_handshake(const key_share_entry& peer) noexcept;

  result<bool> on_hello_retry_request(const server_hello& sh, const handshake_message& m) noexcept;

  result<bool> on_encrypted_extensions(const handshake_message& m) noexcept;

  // A CertificateRequest during the handshake (4.3.2): we answer with no certificate.
  result<bool> on_certificate_request(const handshake_message& m) noexcept;

  result<bool> on_certificate(const handshake_message& m) noexcept;

  // Copies the leaf's key (views into the Certificate message) for the CertificateVerify,
  // which may arrive in a later record.
  result<void> keep_peer_key(const x509::public_key_view& k) noexcept;

  result<bool> on_certificate_verify(const handshake_message& m) noexcept;

  result<bool> on_finished(const handshake_message& m, step& s) noexcept;

  template <class S>
  result<void> finish_handshake(const handshake_message& m) noexcept;

  // --- After the handshake -------------------------------------------------------------

  result<void> on_post_handshake(const handshake_message& m, step& s) noexcept;

  config cfg_;
  share_variant share_;
  session ticket_;
  x509::public_key_view peer_key_;
  std::byte peer_spki_[schemes::max_spki];
  std::byte random_[32]{};
  std::byte session_id_[32]{};
  std::string_view sni_;
  std::string_view host_; // server_name without a trailing dot
  extension_types sent_;  // the extensions of our last ClientHello (write_hello)
  std::size_t alpn_index_ = static_cast<std::size_t>(-1);
  std::uint16_t share_group_ = 0;
  std::uint16_t scheme_ = 0;
  std::uint8_t session_id_size_ = 0;
  state state_ = state::idle;
  bool psk_dropped_ = false;
  bool offer_psk_ = false;
  bool psk_accepted_ = false;
  bool ccs_sent_ = false;
  bool hello_retried_ = false;
  bool certificate_requested_ = false;
};

} // namespace vtr::tls

#include <vtr/tls/detail/client_impl.hpp> // IWYU pragma: export
