// The TLS 1.3 server (RFC 8446), sans-I/O over a static provider (decision 0045); the step
// interface, output sizing and closure are in connection.hpp.
//
// Negotiation, in the provider's order of preference: the first of its suites the client
// offers; the first of its groups the client supports and sent a share for, else (with a
// HelloRetryRequest naming it, 4.1.4) the first it supports; the credential's signature
// scheme, which the client must list. ALPN: the first of the server's protocols the
// client offers (RFC 7301 3.2). SNI (RFC 6066): with a list of names, a name not on it is
// refused (unrecognized_name) and a listed one acknowledged; without a list, any name is
// accepted and none acknowledged.
//
// Resumption: with a ticket sealer, a client that offers psk_dhe_ke gets
// `tickets_per_handshake` NewSessionTickets after its Finished; a ClientHello whose
// pre_shared_key holds a ticket that opens, has not expired and was issued for a suite of
// the negotiated suite's hash resumes with psk_dhe_ke (the binder checked first). Up to
// `max_psk_identities` identities are tried; one that does not open is skipped (a full
// handshake follows, 4.2.11). psk_ke (no ECDHE) is never accepted.
//
// Checks on the client's messages, with the alert for each:
//   a message other than the one the state expects                     unexpected_message
//   no supported_versions, or no TLS 1.3 in it                          protocol_version
//   legacy_version 0x0300 or lower (D.5)                                protocol_version
//   legacy_compression_methods other than the single null method       illegal_parameter
//   no common cipher suite, group or (without a PSK) signature scheme   handshake_failure
//   no supported_groups or key_share; no signature_algorithms without
//     a PSK; pre_shared_key without psk_key_exchange_modes (9.2, 4.2.9) missing_extension
//   a key share for a group not in supported_groups (4.2.8)            illegal_parameter
//   (shares for groups it does not implement are otherwise ignored, however many)
//   after a HelloRetryRequest: not exactly one share, for its group,
//     the suite it named no longer offered, early_data, or anything
//     but key_share, cookie, pre_shared_key and padding changed (4.1.2) illegal_parameter
//   an invalid point or an all-zero X25519 secret (7.4)                 illegal_parameter
//   a server name not among the configured names                       unrecognized_name
//   no ALPN protocol in common (RFC 7301 3.2)                           no_application_protocol
//   a binder that does not verify for the chosen PSK (4.2.11)           decrypt_error
//   a Finished that does not verify                                     decrypt_error
// The codec's own checks (handshake.hpp) and the record layer's (record.hpp) come first.
// Over TCP, quic_transport_parameters is unsupported_extension (RFC 9001 8.2); in QUIC
// mode (quic.hpp) a legacy_session_id is PROTOCOL_VIOLATION, no ALPN protocol (or none
// offered) no_application_protocol, and no quic_transport_parameters missing_extension.
// With with_quic_option<P> (provider.hpp, decision 0207) one server type does both: a
// connection given set_quic() is QUIC's, any other a stream's, each with its own checks.
// 0-RTT is rejected (decision 0045): early data a client sends anyway is skipped by the
// record layer, up to `early_data_skip` bytes (4.2.10). A client Certificate or
// EndOfEarlyData is unexpected_message (none was requested or accepted).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/crypto/ed25519.hpp>
#include <vtr/tls/connection.hpp>
#include <vtr/tls/ticket.hpp>

namespace vtr::tls {

// The signature scheme a signing key produces (RFC 8446 4.2.3). crypto's signers are
// named here; another signer type names it as `static constexpr std::uint16_t tls_scheme`.
template <class S>
struct signer_scheme {};
template <class S>
  requires requires {
    { S::tls_scheme } -> std::convertible_to<std::uint16_t>;
  }
struct signer_scheme<S> {
  static constexpr std::uint16_t code = S::tls_scheme;
};
template <>
struct signer_scheme<crypto::ecdsa_p256_sha256::signer> {
  static constexpr std::uint16_t code = scheme_code::ecdsa_secp256r1_sha256;
};
template <>
struct signer_scheme<crypto::ecdsa_p384_sha384::signer> {
  static constexpr std::uint16_t code = scheme_code::ecdsa_secp384r1_sha384;
};
template <>
struct signer_scheme<crypto::ed25519::signer> {
  static constexpr std::uint16_t code = scheme_code::ed25519;
};

template <class S>
concept tls_signer = requires { signer_scheme<S>::code; };

namespace detail {
template <class Sig>
std::span<const std::byte> signature_bytes(const Sig& s) noexcept {
  if constexpr (requires { s.view(); })
    return s.view();
  else
    return std::span<const std::byte>(s);
}
} // namespace detail

template <tls_provider P, tls_signer Signer>
struct server_config {
  // The generator of the random, the key shares, ticket_age_add and the signatures. No
  // default.
  typename P::random& random;
  // The clock tickets are issued and aged by. No default.
  clock_ref clock;
  // The certificate chain (DER, leaf first) and its leaf's key.
  certificate_chain certificates;
  const Signer& key;
  // Application protocols, in preference order (RFC 7301).
  std::span<const std::string_view> alpn = {};
  // Names served (RFC 6066); empty accepts any.
  std::span<const std::string_view> server_names = {};
  // Seals and opens tickets; none: no tickets, no resumption.
  ticket_ref tickets = {};
  std::uint8_t tickets_per_handshake = 1;
  std::uint32_t ticket_lifetime = 7200; // seconds, at most 604800 (4.6.1)
  // PSK identities tried per ClientHello (each costs an AEAD open).
  std::uint8_t max_psk_identities = 4;
  // Bytes of rejected early data skipped before the client's Finished (4.2.10).
  std::uint32_t early_data_skip = 1u << 16;
  crypto::cpu_features cpu = {};
};

struct server_stats {
  std::uint64_t hello_retries = 0;
  std::uint64_t psk_accepted = 0;
  std::uint64_t psk_refused = 0; // identities that did not open, expired, or another hash
  std::uint64_t tickets_sent = 0;
  std::uint64_t tickets_not_sealed = 0;
};

// The largest ticket a sealer may produce.
inline constexpr std::size_t max_ticket = 512;

// The member functions' bodies are in detail/server_impl.hpp, included at the end.
template <tls_provider P, tls_signer Signer>
class server : public detail::core<P, server<P, Signer>> {
  using base = detail::core<P, server<P, Signer>>;
  friend base;
  using suites = typename P::suites;
  using groups = typename P::groups;
  static constexpr std::uint16_t scheme = signer_scheme<Signer>::code;

public:
  using config = server_config<P, Signer>;

  // `storage` holds a handshake message split across records and bounds the largest
  // ClientHello accepted (2 KiB covers hellos with tickets; tickets are at most 512 bytes).
  server(const config& c, std::span<std::byte> storage) noexcept : base(storage, c.cpu), cfg_(c) {}

  [[nodiscard]] bool resumed() const noexcept { return psk_accepted_; }
  [[nodiscard]] std::string_view alpn() const noexcept {
    return alpn_index_ < cfg_.alpn.size() ? cfg_.alpn[alpn_index_] : std::string_view{};
  }
  // The configured name the client asked for, or empty.
  [[nodiscard]] std::string_view server_name() const noexcept {
    return name_index_ < cfg_.server_names.size() ? cfg_.server_names[name_index_]
                                                  : std::string_view{};
  }
  [[nodiscard]] std::uint16_t key_share_group() const noexcept { return group_; }
  [[nodiscard]] bool hello_retried() const noexcept { return hello_retried_; }
  [[nodiscard]] const server_stats& server_counters() const noexcept { return counters_; }

private:
  enum class state : std::uint8_t { wait_ch, wait_ch2, wait_finished, done };

  result<bool> on_handshake_message(const handshake_message& m, step& s) noexcept;

  static bool same_name(std::string_view a, std::string_view b) noexcept;

  result<bool> on_client_hello(const handshake_message& m) noexcept;

  // The ClientHello's checks that depend on the transport (RFC 9001 8.1, 8.2, 8.4): over
  // QUIC, a legacy_session_id, no ALPN protocol or no quic_transport_parameters; over TCP,
  // quic_transport_parameters. A server without QUIC makes the TCP check inline.
  result<void> check_quic_hello(const client_hello& ch) noexcept
    requires quic_capable<P>;

  // The hash of what a second ClientHello must repeat of the first (4.1.2), under the
  // suite's hash, into `out`.
  void retry_invariant(std::span<const std::byte> body,
                       std::array<std::byte, base::digest_max>& out) const noexcept {
    suites::visit(this->suite_, [&](auto suite) {
      typename decltype(suite)::hash h{};
      client_hello_retry_invariant(body, [&](std::span<const std::byte> s) { h.update(s); });
      const auto d = h.finish();
      std::copy(d.begin(), d.end(), out.begin());
    });
  }

  result<bool> send_hello_retry(const client_hello& ch, const handshake_message& m) noexcept;

  // The first PSK identity that opens to a live ticket of the suite's hash, with its
  // binder checked: its index, or -1 (none: a full handshake). decrypt_error for a binder
  // that does not verify.
  template <class S>
  result<int> choose_psk(const extension* pk, const handshake_message& m,
                         ticket_state& out) noexcept;

  template <class S>
  result<void> answer(const client_hello& ch, const handshake_message& m,
                      const key_share_entry& peer, const extension* pk,
                      bool scheme_offered) noexcept;

  result<bool> on_client_finished(const handshake_message& m, step& s) noexcept;

  template <class S>
  result<void> finish(const handshake_message& m) noexcept;

  // One NewSessionTicket (4.6.1); a ticket that cannot be sealed is counted and skipped.
  template <class S>
  result<void> send_ticket(std::uint8_t index) noexcept;

  result<void> on_post_handshake(const handshake_message&, step&) noexcept {
    return std::unexpected(alert::unexpected_message);
  }

  config cfg_;
  typename base::stored_secret c_ap_;
  server_stats counters_;
  std::array<std::byte, base::digest_max> binding_{};     // session_binding of this connection
  std::array<std::byte, base::digest_max> first_hello_{}; // retry_invariant of the first hello
  std::string_view client_name_;                          // during on_client_hello only
  std::size_t alpn_index_ = static_cast<std::size_t>(-1);
  std::size_t name_index_ = static_cast<std::size_t>(-1);
  std::uint16_t group_ = 0;
  state state_ = state::wait_ch;
  bool psk_accepted_ = false;
  bool psk_dhe_ = false;
  bool ccs_sent_ = false;
  bool hello_retried_ = false;
};

} // namespace vtr::tls

#include <vtr/tls/detail/server_impl.hpp> // IWYU pragma: export
