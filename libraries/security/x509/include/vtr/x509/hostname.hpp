// Server identity checks (RFC 9525, which obsoletes RFC 6125): the reference identity a
// client expects, matched against the leaf's subjectAltName only (never the subject's
// common name).
//
// - DNS names compare as ASCII without case; IDNA A-labels compare as they are (no
//   Unicode). One trailing dot of the reference is ignored.
// - A presented name may be a wildcard only as its whole leftmost label ("*.example.com");
//   it matches exactly one non-empty label. Partial-label wildcards ("f*.example.com",
//   "*x.example.com") and wildcards elsewhere are refused when the certificate is parsed.
//   A wildcard followed by fewer than two labels ("*", "*.com") matches nothing.
// - An IP reference (v4 dotted quad, v6 text) matches iPAddress entries only, never a DNS
//   name; a DNS reference never matches an iPAddress entry.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vtr/x509/certificate.hpp>

namespace vtr::x509 {

// Preferred name syntax (RFC 1034 3.5, RFC 1123 2.1 for leading digits): labels of
// letters, digits and hyphens, 1 to 63 octets, no hyphen first or last, 253 octets in
// all, no empty label (so no trailing dot), and a last label that is not all digits (not
// an IPv4 address). With `wildcard`, the leftmost label may be exactly "*".
bool valid_dns_name(std::string_view name, bool wildcard);

// A dNSName name-constraint base: empty (every name), or the syntax above without a
// wildcard. A leading period is refused (RFC 5280 4.2.1.10 has none for dNSName).
bool valid_dns_constraint(std::string_view name);

// RFC 9525 6.3: whether `presented` (a SAN dNSName, valid by `valid_dns_name(_, true)`)
// matches `reference` (a host name without the trailing dot). ASCII case-insensitive.
bool match_dns(std::string_view presented, std::string_view reference);

// Parses an IPv4 dotted quad (four decimal octets, no leading zeros) into 4 octets, or an
// IPv6 address (RFC 4291 2.2: groups of 1 to 4 hex digits, one "::", an optional dotted
// quad last; no zone) into 16. Returns the length written (4 or 16), or 0.
std::size_t parse_ip(std::string_view text, std::span<std::byte, 16> out);

// The identity holds a copy of the name (at most 253 octets), not a view of the caller's
// string, so a temporary or a reused buffer passed to from_host is safe (review P10C-10).
class reference_identity {
public:
  enum class kind : std::uint8_t { none, dns, ip };
  static constexpr std::size_t max_dns_length = 253;

  // No identity check (for a caller that checks the name itself).
  static constexpr reference_identity none() { return reference_identity{}; }
  // A host name or an IP literal, as a client was asked to connect to it.
  static result<reference_identity> from_host(std::string_view host);
  // An IP address of 4 or 16 octets.
  static result<reference_identity> from_ip(bytes address);

  kind type() const { return kind_; }
  // A view of this object: valid while it lives.
  std::string_view dns() const { return {dns_.data(), dns_len_}; }
  bytes ip() const { return bytes(ip_).first(ip_len_); }

private:
  constexpr reference_identity() = default;
  kind kind_ = kind::none;
  std::uint8_t dns_len_ = 0;
  std::uint8_t ip_len_ = 0;
  std::array<char, max_dns_length> dns_{};
  std::array<std::byte, 16> ip_{};
};

// Whether the leaf's subjectAltName carries the identity: ok, or host_mismatch (also when
// there is no subjectAltName).
[[nodiscard]] result<void> match_host(const certificate& leaf, const reference_identity& id);

} // namespace vtr::x509
