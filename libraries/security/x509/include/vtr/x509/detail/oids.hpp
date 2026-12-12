// Object identifiers of the profile, as DER content octets (internal to x509).
#pragma once

#include <vtr/x509/der.hpp>

namespace vtr::x509::detail::oid {

using der::oid_bytes_v;

// Signature algorithms.
inline constexpr auto& rsa_encryption = oid_bytes_v<0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 1, 1, 1>;
inline constexpr auto& sha256_with_rsa = oid_bytes_v<0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 1, 1, 11>;
inline constexpr auto& sha384_with_rsa = oid_bytes_v<0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 1, 1, 12>;
inline constexpr auto& sha512_with_rsa = oid_bytes_v<0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 1, 1, 13>;
inline constexpr auto& rsassa_pss = oid_bytes_v<0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 1, 1, 10>;
inline constexpr auto& mgf1 = oid_bytes_v<0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 1, 1, 8>;
inline constexpr auto& ecdsa_sha256 = oid_bytes_v<0x2a, 0x86, 0x48, 0xce, 0x3d, 4, 3, 2>;
inline constexpr auto& ecdsa_sha384 = oid_bytes_v<0x2a, 0x86, 0x48, 0xce, 0x3d, 4, 3, 3>;
inline constexpr auto& ed25519 = oid_bytes_v<0x2b, 0x65, 0x70>;
inline constexpr auto& sha256 = oid_bytes_v<0x60, 0x86, 0x48, 0x01, 0x65, 3, 4, 2, 1>;
inline constexpr auto& sha384 = oid_bytes_v<0x60, 0x86, 0x48, 0x01, 0x65, 3, 4, 2, 2>;
inline constexpr auto& sha512 = oid_bytes_v<0x60, 0x86, 0x48, 0x01, 0x65, 3, 4, 2, 3>;

// Keys.
inline constexpr auto& ec_public_key = oid_bytes_v<0x2a, 0x86, 0x48, 0xce, 0x3d, 2, 1>;
inline constexpr auto& p256 = oid_bytes_v<0x2a, 0x86, 0x48, 0xce, 0x3d, 3, 1, 7>;
inline constexpr auto& p384 = oid_bytes_v<0x2b, 0x81, 0x04, 0x00, 0x22>;

// Extensions (2.5.29.x and id-pe).
inline constexpr auto& subject_key_id = oid_bytes_v<0x55, 0x1d, 0x0e>;
inline constexpr auto& key_usage = oid_bytes_v<0x55, 0x1d, 0x0f>;
inline constexpr auto& subject_alt_name = oid_bytes_v<0x55, 0x1d, 0x11>;
inline constexpr auto& basic_constraints = oid_bytes_v<0x55, 0x1d, 0x13>;
inline constexpr auto& name_constraints = oid_bytes_v<0x55, 0x1d, 0x1e>;
inline constexpr auto& authority_key_id = oid_bytes_v<0x55, 0x1d, 0x23>;
inline constexpr auto& ext_key_usage = oid_bytes_v<0x55, 0x1d, 0x25>;
inline constexpr auto& authority_info_access =
    oid_bytes_v<0x2b, 0x06, 0x01, 0x05, 0x05, 0x07, 1, 1>;

// Attribute types. domainComponent (RFC 4519 2.4) compares as a DNS label (RFC 5280 7.3).
inline constexpr auto& domain_component =
    oid_bytes_v<0x09, 0x92, 0x26, 0x89, 0x93, 0xf2, 0x2c, 0x64, 0x01, 0x19>;

// Key purposes.
inline constexpr auto& server_auth = oid_bytes_v<0x2b, 0x06, 0x01, 0x05, 0x05, 0x07, 3, 1>;
inline constexpr auto& client_auth = oid_bytes_v<0x2b, 0x06, 0x01, 0x05, 0x05, 0x07, 3, 2>;
inline constexpr auto& any_eku = oid_bytes_v<0x55, 0x1d, 0x25, 0x00>;

inline bool is(der::bytes v, std::span<const std::byte> o) { return der::equal(v, o); }

} // namespace vtr::x509::detail::oid
