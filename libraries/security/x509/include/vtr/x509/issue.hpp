// Issuing one kind of certificate: the self-signed TLS server leaf a host makes at boot
// (decision 0108 items 18 and 19), written with der_writer.hpp. x509 still names no
// algorithm (decision 0045): the caller signs (`sign`), gives the SubjectPublicKeyInfo and
// the subject key identifier, and only the profile below is written.
//
// The profile (RFC 5280): version 3; the caller's 16-octet serial with its top bit cleared
// (positive, 4.1.2.2); signature ecdsa-with-SHA256, its parameters absent (RFC 5758 3.2),
// in both AlgorithmIdentifiers; issuer = subject = one RDN, commonName as a UTF8String
// (4.1.2.6); validity `not_before` to `not_after`, by default 2026-01-01T00:00:00Z to
// 99991231235959Z (4.1.2.5: no well-defined expiration date, since the image may have no
// clock); the caller's SubjectPublicKeyInfo; extensions, in this order: basicConstraints
// with cA false (an empty SEQUENCE, DEFAULT omitted), critical; keyUsage digitalSignature,
// critical; extKeyUsage id-kp-serverAuth; subjectKeyIdentifier; subjectAltName (the
// dNSNames, then one iPAddress per address), not critical since the subject is not empty
// (4.2.1.6), and omitted when there is neither a name nor an address.
//
// Errors (decision 0096): a profile issue() cannot write is refused with
// `vtr::invalid_argument` (`errc::invalid_argument`): a common name that is empty, over 64
// octets (RFC 5280's ub-common-name) or not printable ASCII (0x20 to 0x7e); a dNSName that
// is not a host name by valid_dns_name (no wildcard); an address of other than 4 or 16
// octets; a serial that is zero once its top bit is cleared. So is a `sign` that returned no
// signature, or one of no octets: nobody could verify the certificate. `out` too small is
// `vtr::out_of_space` (`errc::no_space`): size it with leaf_bound. What `sign` throws passes
// through. After a throw `out` holds nothing usable.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/x509/der.hpp>
#include <vtr/x509/der_writer.hpp>

namespace vtr::x509 {

// What issue() writes into the profile of the header comment; every view is the caller's
// and is read during the call only.
struct leaf_profile {
  // The serial's 16 octets; issue() clears the top bit of the first.
  std::span<const std::byte, 16> serial;
  // The subject's (and issuer's) commonName, 1 to 64 printable ASCII octets.
  std::string_view common_name;
  // The subjectAltName dNSName (a host name, as valid_dns_name); empty: none.
  std::string_view dns_name;
  // The subjectAltName iPAddress entries, 4 (IPv4) or 16 (IPv6) octets each, in order.
  std::span<const std::span<const std::byte>> ip_addresses;
  // The subjectKeyIdentifier: RFC 7093 method 1 (the leftmost 160 bits of the SHA-256 of
  // the subjectPublicKey BIT STRING's value), computed by the caller.
  std::span<const std::byte, 20> subject_key_id;
  der::seconds not_before = der::days_from_civil(2026, 1, 1) * 86400;
  der::seconds not_after = der::days_from_civil(9999, 12, 31) * 86400 + 86399;
};

// The octets of a P-256 SubjectPublicKeyInfo (id-ecPublicKey, prime256v1, the
// uncompressed point).
inline constexpr std::size_t p256_spki_size = 91;
// The largest DER ECDSA P-256 signature (an Ecdsa-Sig-Value of two 33-octet INTEGERs).
inline constexpr std::size_t max_p256_signature = 72;

// Writes the SubjectPublicKeyInfo of the P-256 key whose uncompressed point (0x04 || X ||
// Y) is `point` into `out`, and returns it (all of `out`). The point is not checked: the
// caller's key gives it.
std::span<const std::byte> p256_spki(std::span<const std::byte, 65> point,
                                     std::span<std::byte, p256_spki_size> out) noexcept;

// An upper bound of the octets issue() writes for a profile with a dNSName of
// `dns_name_size` octets (0: none), `ip_count` addresses and a common name of
// `common_name_size` octets, signed with at most max_p256_signature octets: a host sizes
// its certificate buffers with it.
constexpr std::size_t leaf_bound(std::size_t dns_name_size, std::size_t ip_count,
                                 std::size_t common_name_size) noexcept {
  using der::element_size;
  constexpr std::size_t algorithm = 12;                       // SEQUENCE { ecdsa-with-SHA256 }
  constexpr std::size_t fixed_extensions = 14 + 16 + 21 + 31; // bc, ku, eku, ski
  const std::size_t name =
      element_size(element_size(element_size(5 + element_size(common_name_size))));
  std::size_t names = dns_name_size ? element_size(dns_name_size) : 0;
  names += ip_count * element_size(16);
  const std::size_t san = names ? element_size(5 + element_size(element_size(names))) : 0;
  const std::size_t extensions = element_size(element_size(fixed_extensions + san));
  const std::size_t tbs = element_size(5 + element_size(16) + algorithm + 2 * name +
                                       element_size(2 * 17) + p256_spki_size + extensions);
  return element_size(tbs + algorithm + element_size(1 + max_p256_signature));
}

namespace detail {
// Checks `profile` and writes its TBSCertificate at the start of `out`; returns it.
std::span<const std::byte> write_tbs(const leaf_profile& profile, std::span<const std::byte> spki,
                                     std::span<std::byte> out);
std::span<const std::byte> write_tbs_for_names(const leaf_profile& profile,
                                               std::span<const std::string_view> more_names,
                                               std::span<const std::byte> spki,
                                               std::span<std::byte> out);
// With the TBSCertificate of `tbs_size` octets at the start of `out`: moves it behind the
// Certificate's header and writes the signature algorithm and `signature` after it;
// returns the certificate.
std::span<const std::byte> wrap_certificate(std::size_t tbs_size,
                                            std::span<const std::byte> signature,
                                            std::span<std::byte> out);

// No bytes for a signer that said no.
template <class Sig>
std::span<const std::byte> signature_bytes(const Sig& s) noexcept {
  if constexpr (requires { s.has_value(); })
    return s.has_value() ? signature_bytes(*s) : std::span<const std::byte>();
  else if constexpr (requires { s.view(); })
    return s.view();
  else
    return std::span<const std::byte>(s);
}
} // namespace detail

// Writes the certificate of the header comment's profile into `out` and returns it (a
// prefix of `out`). `spki` is the subject's SubjectPublicKeyInfo DER (p256_spki's); `sign`
// is called once, with the TBSCertificate, and returns the DER Ecdsa-Sig-Value: a
// std::span<const std::byte> or an object with view() (crypto's ecdsa signature), read
// before `sign` is called again. A `sign` that can fail returns an std::optional or an
// std::expected of one of these, as crypto's `sign` does. Throws: `invalid_argument`,
// `out_of_space` (the header comment); and what `sign` throws.
template <class Sign>
std::span<const std::byte> issue(const leaf_profile& profile, std::span<const std::byte> spki,
                                 Sign&& sign, std::span<std::byte> out) {
  const std::span<const std::byte> tbs = detail::write_tbs(profile, spki, out);
  const auto signature = sign(tbs);
  return detail::wrap_certificate(tbs.size(), detail::signature_bytes(signature), out);
}

// issue() for a server with several names: `more_names` are dNSNames after the profile's
// `dns_name`, each by the same rule and none empty. leaf_bound counts none of them: each adds
// 4 octets and its own. Throws: as issue().
template <class Sign>
std::span<const std::byte>
issue_for_names(const leaf_profile& profile, std::span<const std::string_view> more_names,
                std::span<const std::byte> spki, Sign&& sign, std::span<std::byte> out) {
  const std::span<const std::byte> tbs =
      detail::write_tbs_for_names(profile, more_names, spki, out);
  const auto signature = sign(tbs);
  return detail::wrap_certificate(tbs.size(), detail::signature_bytes(signature), out);
}

} // namespace vtr::x509
