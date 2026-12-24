// X.509 v3 certificates (RFC 5280 section 4), parsed in place: a `certificate` is a set of
// views into the caller's DER bytes, which must outlive it. Nothing allocates.
//
// The profile (see the README for the decisions):
// - version 3; version 1 only through `parse_trust_anchor` (no extensions, no unique IDs);
//   version 2 never.
// - the TBS signature AlgorithmIdentifier equals the outer one byte for byte.
// - serial numbers positive, at most 20 octets; issuer non-empty; a CA's subject
//   non-empty; an empty subject needs a critical subjectAltName.
// - extensions processed: basicConstraints, keyUsage, extKeyUsage, subjectAltName,
//   nameConstraints, authorityKeyIdentifier, subjectKeyIdentifier, authorityInfoAccess
//   (structure only). Any other critical extension is refused; a repeated OID is refused.
// - algorithms (decision 0045): EC P-256 and P-384 keys (named curves, uncompressed
//   points), Ed25519, RSA with a 2048- to 4096-bit modulus (a multiple of 8); signatures
//   ecdsa-with-SHA256/384, Ed25519, sha256/384/512WithRSAEncryption, and RSASSA-PSS with
//   SHA-256/384/512, MGF1 with the same hash and a salt of the hash's length (what TLS
//   1.3's rsa_pss_rsae_* allow). Other algorithms parse as `unsupported` and fail where
//   used (a signature to check, the leaf's key).
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/x509/der.hpp>
#include <vtr/x509/error.hpp>

namespace vtr::x509 {

using bytes = std::span<const std::byte>;

enum class signature_algorithm : std::uint8_t {
  unsupported,
  ecdsa_sha256,
  ecdsa_sha384,
  ed25519,
  rsa_pkcs1_sha256,
  rsa_pkcs1_sha384,
  rsa_pkcs1_sha512,
  rsa_pss_sha256, // RSASSA-PSS, MGF1 with the same hash, salt = hash length
  rsa_pss_sha384,
  rsa_pss_sha512,
};

enum class key_algorithm : std::uint8_t {
  unsupported,
  ec_p256,
  ec_p384,
  ed25519,
  rsa,
};

// A subject public key as a verifier needs it.
struct public_key_view {
  key_algorithm algorithm = key_algorithm::unsupported;
  bytes spki; // the whole SubjectPublicKeyInfo encoding
  // ec_*: the uncompressed point (0x04 || X || Y); ed25519: the 32-byte key;
  // rsa: the RSAPublicKey encoding.
  bytes key;
  bytes rsa_modulus;  // rsa: big-endian, no leading zero
  bytes rsa_exponent; // rsa: big-endian, no leading zero
};

// Signature verification as x509 needs it (decision 0045: x509 names no algorithm).
// `signature` is the signatureValue BIT STRING's octets: for ECDSA the DER
// Ecdsa-Sig-Value (RFC 3279 2.2.3), for Ed25519 the 64-byte signature, for RSA the big-endian
// signature. `verify` returns true only for a valid signature of `message` under `key` with `alg`.
template <class V>
concept signature_verifier = requires(V& v, signature_algorithm alg, const public_key_view& key,
                                      bytes message, bytes signature) {
  { v.verify(alg, key, message, signature) } -> std::same_as<bool>;
};

// Whether a key of `k` can produce signatures of `a`.
constexpr bool compatible(signature_algorithm a, key_algorithm k) {
  switch (a) {
  case signature_algorithm::ecdsa_sha256:
  case signature_algorithm::ecdsa_sha384:
    return k == key_algorithm::ec_p256 || k == key_algorithm::ec_p384;
  case signature_algorithm::ed25519:
    return k == key_algorithm::ed25519;
  case signature_algorithm::rsa_pkcs1_sha256:
  case signature_algorithm::rsa_pkcs1_sha384:
  case signature_algorithm::rsa_pkcs1_sha512:
  case signature_algorithm::rsa_pss_sha256:
  case signature_algorithm::rsa_pss_sha384:
  case signature_algorithm::rsa_pss_sha512:
    return k == key_algorithm::rsa;
  case signature_algorithm::unsupported:
    break;
  }
  return false;
}

// keyUsage bits (RFC 5280 4.2.1.3), as `1 << n`.
namespace key_usage {
inline constexpr std::uint16_t digital_signature = 1u << 0;
inline constexpr std::uint16_t non_repudiation = 1u << 1;
inline constexpr std::uint16_t key_encipherment = 1u << 2;
inline constexpr std::uint16_t data_encipherment = 1u << 3;
inline constexpr std::uint16_t key_agreement = 1u << 4;
inline constexpr std::uint16_t key_cert_sign = 1u << 5;
inline constexpr std::uint16_t crl_sign = 1u << 6;
inline constexpr std::uint16_t encipher_only = 1u << 7;
inline constexpr std::uint16_t decipher_only = 1u << 8;
} // namespace key_usage

// extKeyUsage purposes this profile recognizes, as flags.
namespace eku {
inline constexpr std::uint8_t server_auth = 1u << 0;
inline constexpr std::uint8_t client_auth = 1u << 1;
inline constexpr std::uint8_t any = 1u << 2; // anyExtendedKeyUsage
} // namespace eku

// GeneralName tags (RFC 5280 4.2.1.6), context-specific numbers.
enum class name_type : std::uint8_t {
  other_name = 0,
  rfc822_name = 1,
  dns_name = 2,
  x400_address = 3,
  directory_name = 4,
  edi_party_name = 5,
  uri = 6,
  ip_address = 7,
  registered_id = 8,
};

struct general_name {
  name_type type;
  // dns_name, rfc822_name, uri: the IA5String; ip_address: the octets; directory_name:
  // the Name encoding (its SEQUENCE); otherwise the content octets.
  bytes value;
};

// Fixed limits of a parse, chosen by the caller. Exceeding one is an error, never a
// truncation.
struct parse_limits {
  std::size_t max_extensions = 24;     // extensions in one certificate
  std::size_t max_general_names = 256; // subjectAltName entries
  std::size_t max_subtrees = 64;       // nameConstraints subtrees, permitted plus excluded
};

// The DNS names among validated GeneralNames content, in their order, for a range-for. It
// looks into the certificate's bytes and not into the `certificate`.
class dns_name_range {
public:
  // At the end, `name_` has no data.
  class iterator {
  public:
    using value_type = std::string_view;
    using difference_type = std::ptrdiff_t;
    iterator() = default;
    explicit iterator(bytes names) : rest_(names) { ++*this; }
    std::string_view operator*() const { return name_; }
    iterator& operator++() {
      name_ = {};
      while (name_.data() == nullptr) {
        const auto next = rest_.next();
        if (!next)
          break;
        if (static_cast<name_type>(next->tag & 0x1f) == name_type::dns_name)
          name_ = der::as_chars(next->content);
      }
      return *this;
    }
    iterator operator++(int) {
      const iterator before = *this;
      ++*this;
      return before;
    }
    bool operator==(const iterator& o) const { return name_.data() == o.name_.data(); }

  private:
    der::reader rest_;
    std::string_view name_;
  };

  explicit dns_name_range(bytes names) : names_(names) {}
  iterator begin() const { return iterator(names_); }
  iterator end() const { return {}; }

private:
  bytes names_;
};

struct certificate {
  bytes der;                    // the whole certificate
  bytes tbs;                    // TBSCertificate encoding (what the signature covers)
  bytes signature_algorithm_id; // the outer AlgorithmIdentifier encoding
  bytes signature;              // signatureValue octets
  signature_algorithm sig_alg = signature_algorithm::unsupported;
  std::uint8_t version = 3; // 1 or 3
  bytes serial;             // INTEGER content octets
  bytes issuer;             // Name encoding (SEQUENCE), compared byte for byte
  bytes subject;            // Name encoding
  der::seconds not_before = 0;
  der::seconds not_after = 0;
  public_key_view key;

  // basicConstraints
  bool has_basic_constraints = false;
  bool basic_constraints_critical = false;
  bool is_ca = false;
  static constexpr std::uint32_t no_path_limit = 0xffffffff;
  std::uint32_t max_path_length = no_path_limit;
  // keyUsage
  bool has_key_usage = false;
  std::uint16_t key_usage = 0;
  // extKeyUsage
  bool has_eku = false;
  std::uint8_t eku = 0;
  // subjectAltName: the GeneralNames content (validated; iterate with for_each_name)
  bool has_san = false;
  bool san_critical = false;
  bytes san;
  // nameConstraints: GeneralSubtrees contents (validated; iterate with for_each_subtree)
  bool has_name_constraints = false;
  bool has_permitted = false;
  bool has_excluded = false;
  bytes permitted;
  bytes excluded;
  // key identifiers (chain-building hints)
  bool has_subject_key_id = false;
  bytes subject_key_id;
  bool has_authority_key_id = false;
  bytes authority_key_id; // keyIdentifier; empty if the extension has none

  // The DNS names it is for, `*.example.com` as it is written. Addresses are not among them.
  dns_name_range dns_names() const { return dns_name_range(san); }

  bool self_issued() const { return der::equal(issuer, subject); }
  // An empty Name is the two octets 30 00.
  bool subject_empty() const { return subject.size() == 2; }
};

// Parses a certificate of this profile (version 3 only).
result<certificate> parse(bytes der, const parse_limits& limits = {});
// The same, also accepting version 1 (an anchor in a trust store).
result<certificate> parse_trust_anchor(bytes der, const parse_limits& limits = {});

// Calls f(general_name) for each name of a validated GeneralNames content (a
// certificate's `san`); stops when f returns false.
template <class F>
void for_each_name(bytes names, F&& f) {
  der::reader r{names};
  while (!r.empty()) {
    auto e = r.next();
    if (!e)
      return;
    const auto type = static_cast<name_type>(e->tag & 0x1f);
    bytes value = e->content;
    if (type == name_type::directory_name) // [4] EXPLICIT Name
      value = der::reader{e->content}.next().value_or(der::element{}).encoding;
    if (!f(general_name{type, value}))
      return;
  }
}

// Calls f(general_name) for the base of each GeneralSubtree of a validated GeneralSubtrees
// content (a certificate's `permitted` or `excluded`); stops when f returns false.
template <class F>
void for_each_subtree(bytes subtrees, F&& f) {
  der::reader r{subtrees};
  while (!r.empty()) {
    auto s = r.enter(der::tag::sequence);
    if (!s)
      return;
    bool more = true;
    for_each_name(s->remaining(), [&](const general_name& n) {
      more = f(n);
      return false; // only the base
    });
    if (!more)
      return;
  }
}

} // namespace vtr::x509
