// The static TLS provider (decision 0045): the cipher suites, key-exchange groups and
// signature schemes a composition offers, as three type lists, and the random generator
// type its secrets come from. Only what a provider lists is compiled in: a provider
// without RSA schemes links no RSA code, one without P-384 no P-384 code.
//
//   provider<suite_list<...>, group_list<...>, scheme_list<...>>
//
// The order of each list is the order of preference: a client offers in it, a server
// chooses by it.
//
// A group (RFC 8446 4.2.7) is group<code, K> for a crypto::key_exchange K; its
// `generate(rng)` draws an ephemeral share from the provider's random generator.
//
// A signature scheme (4.2.3) checks two kinds of signature: the server's CertificateVerify
// (`verify`, when `certificate_verify` is true; the RSASSA-PKCS1-v1_5 schemes are for
// certificates only) and the signatures in certificates (`covers` and
// `verify_certificate`, by X.509 algorithm and key type), which the chain validation of
// authenticate.hpp calls through x509's verifier hook. `max_spki` bounds the
// SubjectPublicKeyInfo of a key the scheme accepts: a client keeps the leaf's key between
// the Certificate and CertificateVerify messages in a buffer of the largest.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/crypto/concepts.hpp>
#include <vtr/crypto/ecdh.hpp>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/crypto/ed25519.hpp>
#include <vtr/crypto/error.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/crypto/rsa.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/crypto/x25519.hpp>
#include <vtr/tls/key_schedule.hpp>
#include <vtr/tls/suites.hpp>
#include <vtr/x509/certificate.hpp>

namespace vtr::tls {

// --- Groups ------------------------------------------------------------------------------

namespace group_code {
inline constexpr std::uint16_t secp256r1 = 0x0017;
inline constexpr std::uint16_t secp384r1 = 0x0018;
inline constexpr std::uint16_t x25519 = 0x001d;
} // namespace group_code

template <std::uint16_t Code, crypto::key_exchange K>
struct group {
  static constexpr std::uint16_t code = Code;
  using share = K;
  // A fresh ephemeral share; fails only when the generator fails. crypto's DRBG goes to
  // the key type's own generate; another generator's bytes become the private key, drawn
  // again (a bounded number of times) when they are not a valid scalar.
  template <class Rng>
  [[nodiscard]] static std::expected<K, crypto::error> generate(Rng& rng) noexcept {
    if constexpr (requires { K::generate(rng); }) {
      return K::generate(rng);
    } else {
      for (int attempt = 0; attempt < 16; ++attempt) {
        secret_bytes<K::private_key_size> raw;
        if (!rng.generate(raw.data()))
          return std::unexpected(crypto::error::entropy_failure);
        std::expected<K, crypto::error> k = K::from_private(raw.view());
        if (k)
          return k;
      }
      return std::unexpected(crypto::error::retries_exhausted);
    }
  }
};

using x25519 = group<group_code::x25519, crypto::x25519>;
using secp256r1 = group<group_code::secp256r1, crypto::ecdh_p256>;
using secp384r1 = group<group_code::secp384r1, crypto::ecdh_p384>;

template <class G>
concept key_share_group = requires {
  { G::code } -> std::convertible_to<std::uint16_t>;
  typename G::share;
} && crypto::key_exchange<typename G::share>;

template <key_share_group... G>
struct group_list {
  static_assert(sizeof...(G) > 0, "a group list names at least one group");
  static constexpr std::size_t size = sizeof...(G);
  static constexpr std::uint16_t codes[sizeof...(G)] = {G::code...};
  template <template <class...> class F>
  using apply = F<G...>;

  [[nodiscard]] static constexpr bool contains(std::uint16_t code) noexcept {
    return ((G::code == code) || ...);
  }
  // Calls f(G{}) for the group with this code point; false when the list has none.
  template <class F>
  static bool visit(std::uint16_t code, F&& f) {
    return ((G::code == code ? (f(G{}), true) : false) || ...);
  }
};

// --- Signature schemes -----------------------------------------------------------------

namespace scheme_code {
inline constexpr std::uint16_t rsa_pkcs1_sha256 = 0x0401;
inline constexpr std::uint16_t rsa_pkcs1_sha384 = 0x0501;
inline constexpr std::uint16_t rsa_pkcs1_sha512 = 0x0601;
inline constexpr std::uint16_t ecdsa_secp256r1_sha256 = 0x0403;
inline constexpr std::uint16_t ecdsa_secp384r1_sha384 = 0x0503;
inline constexpr std::uint16_t rsa_pss_rsae_sha256 = 0x0804;
inline constexpr std::uint16_t rsa_pss_rsae_sha384 = 0x0805;
inline constexpr std::uint16_t rsa_pss_rsae_sha512 = 0x0806;
inline constexpr std::uint16_t ed25519 = 0x0807;
} // namespace scheme_code

using x509_bytes = std::span<const std::byte>;

namespace detail {
template <class H>
crypto::digest_of<H> digest(x509_bytes m) noexcept {
  H h;
  h.update(m);
  return h.finish();
}
} // namespace detail

// ecdsa_secp256r1_sha256: P-256 keys. In certificates it also checks ecdsa-with-SHA384 by
// a P-256 key (FIPS 186-5 allows another hash than the curve's).
struct ecdsa_secp256r1_sha256 {
  static constexpr std::uint16_t code = scheme_code::ecdsa_secp256r1_sha256;
  static constexpr bool certificate_verify = true;
  static constexpr std::size_t max_spki = 91;
  using V = crypto::ecdsa_p256_sha256;
  [[nodiscard]] static bool verify(const x509::public_key_view& k, x509_bytes m,
                                   x509_bytes sig) noexcept {
    return k.algorithm == x509::key_algorithm::ec_p256 && V::verify(k.key, m, sig);
  }
  [[nodiscard]] static constexpr bool covers(x509::signature_algorithm a,
                                             x509::key_algorithm k) noexcept {
    return k == x509::key_algorithm::ec_p256 && (a == x509::signature_algorithm::ecdsa_sha256 ||
                                                 a == x509::signature_algorithm::ecdsa_sha384);
  }
  [[nodiscard]] static bool verify_certificate(x509::signature_algorithm a,
                                               const x509::public_key_view& k, x509_bytes m,
                                               x509_bytes sig) noexcept {
    if (a == x509::signature_algorithm::ecdsa_sha256)
      return V::verify(k.key, m, sig);
    const auto d = detail::digest<crypto::sha384>(m);
    return V::verify_digest(k.key, d, sig);
  }
};

// ecdsa_secp384r1_sha384: P-384 keys; in certificates also ecdsa-with-SHA256 by a P-384
// key.
struct ecdsa_secp384r1_sha384 {
  static constexpr std::uint16_t code = scheme_code::ecdsa_secp384r1_sha384;
  static constexpr bool certificate_verify = true;
  static constexpr std::size_t max_spki = 120;
  using V = crypto::ecdsa_p384_sha384;
  [[nodiscard]] static bool verify(const x509::public_key_view& k, x509_bytes m,
                                   x509_bytes sig) noexcept {
    return k.algorithm == x509::key_algorithm::ec_p384 && V::verify(k.key, m, sig);
  }
  [[nodiscard]] static constexpr bool covers(x509::signature_algorithm a,
                                             x509::key_algorithm k) noexcept {
    return k == x509::key_algorithm::ec_p384 && (a == x509::signature_algorithm::ecdsa_sha256 ||
                                                 a == x509::signature_algorithm::ecdsa_sha384);
  }
  [[nodiscard]] static bool verify_certificate(x509::signature_algorithm a,
                                               const x509::public_key_view& k, x509_bytes m,
                                               x509_bytes sig) noexcept {
    if (a == x509::signature_algorithm::ecdsa_sha384)
      return V::verify(k.key, m, sig);
    const auto d = detail::digest<crypto::sha256>(m);
    return V::verify_digest(k.key, d, sig);
  }
};

struct ed25519 {
  static constexpr std::uint16_t code = scheme_code::ed25519;
  static constexpr bool certificate_verify = true;
  static constexpr std::size_t max_spki = 44;
  [[nodiscard]] static bool verify(const x509::public_key_view& k, x509_bytes m,
                                   x509_bytes sig) noexcept {
    return k.algorithm == x509::key_algorithm::ed25519 && crypto::ed25519::verify(k.key, m, sig);
  }
  [[nodiscard]] static constexpr bool covers(x509::signature_algorithm a,
                                             x509::key_algorithm k) noexcept {
    return a == x509::signature_algorithm::ed25519 && k == x509::key_algorithm::ed25519;
  }
  [[nodiscard]] static bool verify_certificate(x509::signature_algorithm,
                                               const x509::public_key_view& k, x509_bytes m,
                                               x509_bytes sig) noexcept {
    return crypto::ed25519::verify(k.key, m, sig);
  }
};

// An RSA SubjectPublicKeyInfo of a 4096-bit key: the largest crypto verifies.
inline constexpr std::size_t max_rsa_spki = 550;

// rsa_pss_rsae_*: RSASSA-PSS with an rsaEncryption key, in CertificateVerify and in
// certificates (X.509's RSASSA-PSS with MGF1 of the same hash and a hash-length salt).
template <std::uint16_t Code, crypto::hash H, x509::signature_algorithm Alg>
struct rsa_pss_rsae {
  static constexpr std::uint16_t code = Code;
  static constexpr bool certificate_verify = true;
  static constexpr std::size_t max_spki = max_rsa_spki;
  using V = crypto::rsa_pss<H>;
  [[nodiscard]] static bool verify(const x509::public_key_view& k, x509_bytes m,
                                   x509_bytes sig) noexcept {
    return k.algorithm == x509::key_algorithm::rsa &&
           V::verify({k.rsa_modulus, k.rsa_exponent}, m, sig);
  }
  [[nodiscard]] static constexpr bool covers(x509::signature_algorithm a,
                                             x509::key_algorithm k) noexcept {
    return a == Alg && k == x509::key_algorithm::rsa;
  }
  [[nodiscard]] static bool verify_certificate(x509::signature_algorithm,
                                               const x509::public_key_view& k, x509_bytes m,
                                               x509_bytes sig) noexcept {
    return V::verify({k.rsa_modulus, k.rsa_exponent}, m, sig);
  }
};

// rsa_pkcs1_*: certificates only (RFC 8446 4.2.3: never in CertificateVerify).
template <std::uint16_t Code, crypto::hash H, x509::signature_algorithm Alg>
struct rsa_pkcs1 {
  static constexpr std::uint16_t code = Code;
  static constexpr bool certificate_verify = false;
  static constexpr std::size_t max_spki = max_rsa_spki;
  using V = crypto::rsa_pkcs1<H>;
  [[nodiscard]] static bool verify(const x509::public_key_view&, x509_bytes, x509_bytes) noexcept {
    return false;
  }
  [[nodiscard]] static constexpr bool covers(x509::signature_algorithm a,
                                             x509::key_algorithm k) noexcept {
    return a == Alg && k == x509::key_algorithm::rsa;
  }
  [[nodiscard]] static bool verify_certificate(x509::signature_algorithm,
                                               const x509::public_key_view& k, x509_bytes m,
                                               x509_bytes sig) noexcept {
    return V::verify({k.rsa_modulus, k.rsa_exponent}, m, sig);
  }
};

using rsa_pss_rsae_sha256 = rsa_pss_rsae<scheme_code::rsa_pss_rsae_sha256, crypto::sha256,
                                         x509::signature_algorithm::rsa_pss_sha256>;
using rsa_pss_rsae_sha384 = rsa_pss_rsae<scheme_code::rsa_pss_rsae_sha384, crypto::sha384,
                                         x509::signature_algorithm::rsa_pss_sha384>;
using rsa_pss_rsae_sha512 = rsa_pss_rsae<scheme_code::rsa_pss_rsae_sha512, crypto::sha512,
                                         x509::signature_algorithm::rsa_pss_sha512>;
using rsa_pkcs1_sha256 = rsa_pkcs1<scheme_code::rsa_pkcs1_sha256, crypto::sha256,
                                   x509::signature_algorithm::rsa_pkcs1_sha256>;
using rsa_pkcs1_sha384 = rsa_pkcs1<scheme_code::rsa_pkcs1_sha384, crypto::sha384,
                                   x509::signature_algorithm::rsa_pkcs1_sha384>;
using rsa_pkcs1_sha512 = rsa_pkcs1<scheme_code::rsa_pkcs1_sha512, crypto::sha512,
                                   x509::signature_algorithm::rsa_pkcs1_sha512>;

template <class S>
concept signature_scheme =
    requires(const x509::public_key_view& k, x509_bytes b, x509::signature_algorithm a) {
      { S::code } -> std::convertible_to<std::uint16_t>;
      { S::certificate_verify } -> std::convertible_to<bool>;
      { S::max_spki } -> std::convertible_to<std::size_t>;
      { S::verify(k, b, b) } -> std::same_as<bool>;
      { S::covers(a, x509::key_algorithm::rsa) } -> std::same_as<bool>;
      { S::verify_certificate(a, k, b, b) } -> std::same_as<bool>;
    };

template <signature_scheme... S>
struct scheme_list {
  static_assert(sizeof...(S) > 0, "a scheme list names at least one scheme");
  static constexpr std::size_t size = sizeof...(S);
  static constexpr std::uint16_t codes[sizeof...(S)] = {S::code...};
  static constexpr std::size_t max_spki = std::max({S::max_spki...});

  [[nodiscard]] static constexpr bool contains(std::uint16_t code) noexcept {
    return ((S::code == code) || ...);
  }
  // Whether `code` is a scheme of this list usable in a CertificateVerify.
  [[nodiscard]] static constexpr bool certificate_verify(std::uint16_t code) noexcept {
    return ((S::code == code && S::certificate_verify) || ...);
  }
  // The CertificateVerify check of the scheme `code` (false for a code not listed).
  [[nodiscard]] static bool verify(std::uint16_t code, const x509::public_key_view& k, x509_bytes m,
                                   x509_bytes sig) noexcept {
    bool ok = false;
    (void)((S::code == code && S::certificate_verify ? (ok = S::verify(k, m, sig), true) : false) ||
           ...);
    return ok;
  }
  // A certificate's signature, by the first listed scheme that covers its algorithm and
  // the issuer's key type; false when none does.
  [[nodiscard]] static bool verify_certificate(x509::signature_algorithm a,
                                               const x509::public_key_view& k, x509_bytes m,
                                               x509_bytes sig) noexcept {
    bool ok = false;
    (void)((S::covers(a, k.algorithm) ? (ok = S::verify_certificate(a, k, m, sig), true) : false) ||
           ...);
    return ok;
  }
};

// --- Provider ----------------------------------------------------------------------------

// The random generator a provider draws from: secrets (key shares, the ticket age mask)
// and the hello randoms. crypto::hmac_drbg is one.
template <class R>
concept random_generator = requires(R& r, std::span<std::byte> out) {
  { r.generate(out) } -> std::same_as<bool>;
};

template <class Suites, class Groups, class Schemes, random_generator Random = crypto::hmac_drbg>
struct provider {
  using suites = Suites;
  using groups = Groups;
  using schemes = Schemes;
  using random = Random;
};

template <class P>
concept tls_provider = requires {
  typename P::suites;
  typename P::groups;
  typename P::schemes;
  typename P::random;
  P::suites::size;
  P::groups::size;
  P::schemes::size;
} && random_generator<typename P::random>;

// Optional features, selected at compile time so that a provider without them carries no
// code or connection state for them (decision 0047 amendment 2):
//   static constexpr bool exporter = true;
//       keying material exporters (RFC 8446 7.5): export_keying_material()
//   static constexpr std::uint16_t record_size_limit = N;   (64 <= N <= 2^14 + 1)
//       RFC 8449: advertise N, and honour the limit the peer advertises
//   static constexpr bool quic_transport = true;
//       the handshake for QUIC (RFC 9001, quic.hpp): no records; handshake bytes and
//       secrets per encryption level go to a quic_handler
//   static constexpr bool quic_optional = true;   (a server only; decision 0217)
//       either transport, chosen per connection: records over a stream, or QUIC once
//       set_quic() is called. One server type then serves both, so a program with TLS
//       over TCP and over QUIC links one copy of the state machine; each connection
//       carries the QUIC state, and each QUIC difference is a branch on its handler
// with_exporter<P>, with_record_size_limit<P, N>, with_quic<P> and with_quic_option<P> add
// them to a provider. with_quic over a provider with quic_optional is QUIC only.
template <class P>
inline constexpr bool has_exporter = requires { requires P::exporter; };
template <class P>
inline constexpr bool is_quic = requires { requires P::quic_transport; };
template <class P>
inline constexpr bool has_quic_option = requires { requires P::quic_optional; };
// The handshake can run over QUIC: always (is_quic) or per connection (has_quic_option).
template <class P>
inline constexpr bool quic_capable = is_quic<P> || has_quic_option<P>;
template <class P>
inline constexpr std::uint16_t record_size_limit_of = 0;
template <class P>
  requires requires {
    { P::record_size_limit } -> std::convertible_to<std::uint16_t>;
  }
inline constexpr std::uint16_t record_size_limit_of<P> = P::record_size_limit;

template <class P>
struct with_exporter : P {
  static constexpr bool exporter = true;
};
// RFC 8449's limit is about records, which QUIC does not have: the two do not combine, in
// either order (each wrapper refuses the other underneath it, and the connection refuses a
// provider that sets both by hand). The same holds for with_quic_option.
template <class P, std::uint16_t N>
  requires(N >= 64 && N <= (1u << 14) + 1 && !quic_capable<P>)
struct with_record_size_limit : P {
  static constexpr std::uint16_t record_size_limit = N;
};
template <class P>
  requires(record_size_limit_of<P> == 0)
struct with_quic : P {
  static constexpr bool quic_transport = true;
};
template <class P>
  requires(record_size_limit_of<P> == 0 && !is_quic<P>)
struct with_quic_option : P {
  static constexpr bool quic_optional = true;
};

// Everything vtr implements, in its order of preference.
using default_groups = group_list<x25519, secp256r1, secp384r1>;
using default_schemes = scheme_list<ecdsa_secp256r1_sha256, ed25519, ecdsa_secp384r1_sha384,
                                    rsa_pss_rsae_sha256, rsa_pss_rsae_sha384, rsa_pss_rsae_sha512,
                                    rsa_pkcs1_sha256, rsa_pkcs1_sha384, rsa_pkcs1_sha512>;
using default_provider = provider<default_suites, default_groups, default_schemes>;

} // namespace vtr::tls
