// Errors of the X.509 library: one enum for the DER reader, the certificate profile and
// path validation, so a TLS stack can map any of them to an alert (`to_alert`).
#pragma once

#include <cstdint>
#include <expected>
#include <string_view>

namespace vtr::x509 {

enum class error : std::uint8_t {
  // DER (X.690 section 10) encoding.
  truncated,      // an element runs past the end of its container
  bad_tag,        // high-tag-number form, or a constructed or primitive form the type forbids
  bad_length,     // indefinite form, a non-minimal length, or a length over 2^32 - 1
  unexpected_tag, // an element other than the one the structure requires
  trailing_data,  // bytes after the last element of a structure
  bad_integer,    // empty or non-minimal INTEGER, or a value out of the expected range
  bad_boolean,    // BOOLEAN other than 0x00 or 0xff, or one byte
  bad_bit_string, // unused-bits count over 7, unused bits not zero, or a named bit list
                  // (keyUsage) with trailing zero bits
  bad_oid,        // empty, non-minimal or unterminated OBJECT IDENTIFIER
  bad_time,       // not YYMMDDHHMMSSZ / YYYYMMDDHHMMSSZ, or an impossible date
  bad_string,     // a string with characters its type does not allow
  // Certificate profile (RFC 5280 section 4).
  bad_version,                  // v2, v1 outside a trust anchor, or extensions or unique IDs in v1
  bad_serial,                   // zero, negative or longer than 20 octets
  bad_name,                     // malformed Name, empty issuer, empty subject of a CA
  signature_algorithm_mismatch, // TBS signature differs from the outer signatureAlgorithm
  bad_algorithm_parameters,     // parameters a known algorithm does not allow
  bad_public_key,               // malformed key of a supported algorithm
  bad_extension,                // malformed or misplaced extension
  duplicate_extension,          // an extension OID appears twice
  unknown_critical_extension,   // a critical extension this profile does not process
  too_many_extensions,          // over parse_limits::max_extensions
  too_many_names,               // over parse_limits::max_general_names
  too_many_subtrees,            // over parse_limits::max_subtrees
  // Algorithms (RFC 5280 4.1.1.2, 4.1.2.7; decision 0045's set).
  unsupported_signature_algorithm,
  unsupported_public_key,
  // Path validation (RFC 5280 section 6).
  expired,
  not_yet_valid,
  unknown_issuer,              // no trust anchor reachable
  not_a_ca,                    // an issuer without basicConstraints cA (or a v1 intermediate)
  path_length_exceeded,        // basicConstraints pathLenConstraint
  key_usage,                   // keyUsage forbids the use (keyCertSign, digitalSignature)
  extended_key_usage,          // extKeyUsage without the purpose
  name_constraints,            // a name outside the permitted or inside the excluded subtrees
  unsupported_name_constraint, // a constraint of a type this profile cannot evaluate
  bad_signature,               // the verifier refused, or the key cannot verify the algorithm
  chain_too_long,              // over verify_options::max_intermediates
  too_many_certificates,       // the peer sent more certificates than the workspace holds
  search_budget,               // over verify_options::max_signature_checks or max_name_comparisons
  // Host-name matching (RFC 9525).
  host_mismatch,
  bad_reference_identity, // the expected name is not a host name or IP literal
  // Distrust: what a system refuses whoever signed it.
  distrusted,       // the verifier refuses a certificate of the only path
  unsupported_list, // a list of distrusted certificates of a kind that is not known
};

template <class T>
using result = std::expected<T, error>;

// TLS alert descriptions (RFC 8446 6.2) for the errors above.
enum class alert : std::uint8_t {
  bad_certificate = 42,
  unsupported_certificate = 43,
  certificate_expired = 45,
  certificate_unknown = 46,
  unknown_ca = 48,
  decode_error = 50,
};

constexpr alert to_alert(error e) {
  switch (e) {
  case error::truncated:
  case error::bad_tag:
  case error::bad_length:
  case error::unexpected_tag:
  case error::trailing_data:
  case error::bad_integer:
  case error::bad_boolean:
  case error::bad_bit_string:
  case error::bad_oid:
  case error::bad_time:
  case error::bad_string:
    return alert::decode_error;
  case error::unsupported_signature_algorithm:
  case error::unsupported_public_key:
  case error::unsupported_name_constraint:
  case error::unknown_critical_extension:
  case error::extended_key_usage:
  case error::key_usage:
    return alert::unsupported_certificate;
  case error::expired:
  case error::not_yet_valid:
    return alert::certificate_expired;
  case error::unknown_issuer:
    return alert::unknown_ca;
  case error::too_many_certificates:
  case error::search_budget:
  case error::bad_reference_identity:
    return alert::certificate_unknown;
  default:
    return alert::bad_certificate;
  }
}

constexpr std::string_view to_string(error e) {
  switch (e) {
  case error::truncated:
    return "truncated";
  case error::bad_tag:
    return "bad_tag";
  case error::bad_length:
    return "bad_length";
  case error::unexpected_tag:
    return "unexpected_tag";
  case error::trailing_data:
    return "trailing_data";
  case error::bad_integer:
    return "bad_integer";
  case error::bad_boolean:
    return "bad_boolean";
  case error::bad_bit_string:
    return "bad_bit_string";
  case error::bad_oid:
    return "bad_oid";
  case error::bad_time:
    return "bad_time";
  case error::bad_string:
    return "bad_string";
  case error::bad_version:
    return "bad_version";
  case error::bad_serial:
    return "bad_serial";
  case error::bad_name:
    return "bad_name";
  case error::signature_algorithm_mismatch:
    return "signature_algorithm_mismatch";
  case error::bad_algorithm_parameters:
    return "bad_algorithm_parameters";
  case error::bad_public_key:
    return "bad_public_key";
  case error::bad_extension:
    return "bad_extension";
  case error::duplicate_extension:
    return "duplicate_extension";
  case error::unknown_critical_extension:
    return "unknown_critical_extension";
  case error::too_many_extensions:
    return "too_many_extensions";
  case error::too_many_names:
    return "too_many_names";
  case error::too_many_subtrees:
    return "too_many_subtrees";
  case error::unsupported_signature_algorithm:
    return "unsupported_signature_algorithm";
  case error::unsupported_public_key:
    return "unsupported_public_key";
  case error::expired:
    return "expired";
  case error::not_yet_valid:
    return "not_yet_valid";
  case error::unknown_issuer:
    return "unknown_issuer";
  case error::not_a_ca:
    return "not_a_ca";
  case error::path_length_exceeded:
    return "path_length_exceeded";
  case error::key_usage:
    return "key_usage";
  case error::extended_key_usage:
    return "extended_key_usage";
  case error::name_constraints:
    return "name_constraints";
  case error::unsupported_name_constraint:
    return "unsupported_name_constraint";
  case error::bad_signature:
    return "bad_signature";
  case error::chain_too_long:
    return "chain_too_long";
  case error::too_many_certificates:
    return "too_many_certificates";
  case error::search_budget:
    return "search_budget";
  case error::host_mismatch:
    return "host_mismatch";
  case error::bad_reference_identity:
    return "bad_reference_identity";
  case error::distrusted:
    return "distrusted";
  case error::unsupported_list:
    return "unsupported_list";
  }
  return "?";
}

} // namespace vtr::x509
