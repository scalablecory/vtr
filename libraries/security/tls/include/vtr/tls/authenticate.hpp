// Server authentication for a TLS client: the adapter from x509's signature-verifier hook
// to a provider's signature schemes, and the authenticator that validates a server's
// chain with x509 against the caller's trust anchors and host name.
//
// x509 names no algorithm (decision 0045): it calls `verify(algorithm, key, message,
// signature)` on a verifier the caller passes. x509_signature_verifier<Schemes> answers it
// with the first scheme of the list that covers the algorithm and the issuer's key type
// (provider.hpp), so a provider without RSA schemes refuses RSA-signed certificates and
// links no RSA code. It lives here, not in x509, because x509 does not depend on crypto
// and tls depends on both.
//
// A client takes any `authenticator`: x509_authenticator is the RFC 5280 path validation
// with RFC 9525 name matching; tests pin a certificate instead. The returned key is a view
// into chain[0].
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/tls/alert.hpp>
#include <vtr/tls/connection.hpp>
#include <vtr/tls/provider.hpp>
#include <vtr/x509/certificate.hpp>
#include <vtr/x509/error.hpp>
#include <vtr/x509/hostname.hpp>
#include <vtr/x509/path.hpp>

namespace vtr::tls {

// Validates `chain` for `host` (the name the client connects to; empty when it gave none)
// at `now` (seconds since the Unix epoch) and returns the leaf's public key, or the alert
// to send (RFC 8446 6.2: bad_certificate, unsupported_certificate, certificate_expired,
// unknown_ca, certificate_unknown). `max_chain`: the most certificates it takes; a
// longer chain is refused (certificate_unknown) before it is called.
template <class A>
concept authenticator = requires(A& a, certificate_chain chain, std::string_view host,
                                 std::int64_t now) {
  { A::max_chain } -> std::convertible_to<std::size_t>;
  { a.authenticate(chain, host, now) } -> std::same_as<result<x509::public_key_view>>;
};

template <class Schemes>
struct x509_signature_verifier {
  std::size_t calls = 0;
  bool verify(x509::signature_algorithm a, const x509::public_key_view& key, x509::bytes message,
              x509::bytes signature) noexcept {
    ++calls;
    return Schemes::verify_certificate(a, key, message, signature);
  }
};

template <class Schemes, std::size_t MaxChain = 8>
class x509_authenticator {
public:
  static constexpr std::size_t max_chain = MaxChain;

  // `anchors`: parsed trust anchors (x509::parse_trust_anchor), which must outlive this.
  // `require_name`: refuse a connection with no host name (no identity to check) with
  // certificate_unknown; false accepts any name the chain carries.
  explicit x509_authenticator(std::span<const x509::certificate> anchors,
                              x509::verify_options options = {}, bool require_name = true) noexcept
      : anchors_(anchors), options_(options), require_name_(require_name) {}

  [[nodiscard]] result<x509::public_key_view>
  authenticate(certificate_chain chain, std::string_view host, std::int64_t now) noexcept {
    auto id = host.empty() ? x509::result<x509::reference_identity>(
                                 x509::reference_identity::none())
                           : x509::reference_identity::from_host(host);
    if (!id || (host.empty() && require_name_))
      return refuse(id ? x509::error::bad_reference_identity : id.error());
    x509_signature_verifier<Schemes> verifier;
    auto path = x509::verify_chain<MaxChain>(chain, anchors_, now, *id, verifier, options_);
    if (!path)
      return refuse(path.error());
    auto leaf = x509::parse(chain[0], options_.limits);
    if (!leaf) // verify_chain parsed it already
      return refuse(leaf.error());
    return leaf->key;
  }

  // Why the last refusal happened.
  [[nodiscard]] x509::error last_error() const noexcept { return last_; }

private:
  std::unexpected<alert> refuse(x509::error e) noexcept {
    last_ = e;
    return std::unexpected(static_cast<alert>(x509::to_alert(e)));
  }

  std::span<const x509::certificate> anchors_;
  x509::verify_options options_;
  x509::error last_{};
  bool require_name_;
};

} // namespace vtr::tls
