// Certification path validation (RFC 5280 section 6.1, the subset this profile needs):
// from the peer's leaf through its intermediates (in any order, extras allowed) to a
// trust anchor in a caller's store, at a caller's time. No clock, no allocation.
//
// Building is a depth-first search: at each certificate, candidate issuers are those whose
// subject equals its issuer byte for byte, anchors before intermediates, and among each,
// those whose subjectKeyIdentifier agrees with its authorityKeyIdentifier first. A
// candidate that fails a check is skipped and the search backtracks, so an expired
// cross-sign or a wrong intermediate does not hide a good path. The search is bounded by
// `max_intermediates` (depth), `max_signature_checks` and `max_name_comparisons` (work);
// every recursion step costs a signature check and the name-constraint comparisons it
// makes, so the work is at most max_signature_checks times the candidates scanned plus
// max_name_comparisons comparisons of bounded names.
//
// Checks, for each certificate used as an issuer (intermediates and the anchor; a v1
// anchor has no extensions to check): validity at `now`; basicConstraints present,
// critical and cA; keyUsage, if present, with keyCertSign; extKeyUsage, if present, with
// the purpose or anyExtendedKeyUsage; a subjectKeyIdentifier; pathLenConstraint against
// the non-self-issued intermediates below it; its nameConstraints against every
// certificate below it (self-issued intermediates excepted, RFC 5280 6.1.3 b); the
// signature of the certificate below it, through the verifier. For the leaf: validity;
// keyUsage, if present, with `leaf_key_usage` (digitalSignature); extKeyUsage, if
// present, with the purpose (anyExtendedKeyUsage alone is refused); a supported key; the
// reference identity. Every certificate from the peer that is not self-issued carries an
// authorityKeyIdentifier (with a keyIdentifier); the anchor is trusted as configured.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/x509/certificate.hpp>
#include <vtr/x509/hostname.hpp>

namespace vtr::x509 {

enum class key_purpose : std::uint8_t { server_auth, client_auth };

struct verify_options {
  key_purpose purpose = key_purpose::server_auth;
  // keyUsage bits the leaf must have when it has the extension. TLS 1.3 signs with the
  // leaf's key (RFC 8446 4.4.2.2), hence digitalSignature; 0 checks nothing.
  std::uint16_t leaf_key_usage = key_usage::digital_signature;
  // Intermediates in a path, not counting the leaf, the anchor or self-issued
  // intermediates (a key rollover is one logical CA). The path never holds a peer
  // certificate twice, so it is at most the peer's certificate count deep either way.
  std::size_t max_intermediates = 6;
  // Signature verifications one call may make, over every path it tries.
  std::size_t max_signature_checks = 32;
  // Name-constraint comparisons one call may make, over every path it tries: one per
  // subtree visited for each name of a certificate below a constrained CA (review
  // P10C-11). A comparison is bounded by the names' lengths, so with this the search's
  // work is bounded however the peer shapes its intermediates' constraints.
  std::size_t max_name_comparisons = 16384;
  parse_limits limits;
};

template <std::size_t N>
struct verified_path {
  std::size_t length = 0;                   // certificates from the peer in the path
  std::array<std::uint8_t, N> peer_index{}; // the path, leaf (index 0) first
  std::size_t anchor = 0;                   // index of the anchor in the store
};

// A signature_verifier that also knows certificates which are refused whoever signed them.
template <class V>
concept distrusting_verifier =
    signature_verifier<V> && requires(V& verifier, const certificate& cert) {
      { verifier.distrusts(cert) } -> std::same_as<bool>;
    };

namespace detail {

using verify_fn = bool (*)(void* ctx, signature_algorithm, const public_key_view&, bytes, bytes);

struct search_input {
  std::span<const certificate> peer; // [0] is the leaf
  std::span<const bool> usable;      // peer certificates that parsed
  std::span<const certificate> anchors;
  der::seconds now;
  const reference_identity* identity;
  const verify_options* options;
  verify_fn verify;
  void* ctx;
};

// check_name_constraints, spending `budget` (search_budget when it runs out).
[[nodiscard]] result<void> check_name_constraints(const certificate& ca, const certificate& subject,
                                                  std::size_t& budget);

// Checks the leaf and searches for a path; writes it to `path` (size >= peer.size()). With
// an error, `length` is the peer certificate that it is about, or peer.size() for an anchor.
[[nodiscard]] result<void> verify(const search_input& in, std::span<std::uint8_t> path,
                                  std::size_t& length, std::size_t& anchor);

} // namespace detail

// Checks one certificate's names against a CA's nameConstraints (RFC 5280 4.2.1.10):
// dNSName and iPAddress subjectAltNames, and directoryName (the subject and directoryName
// subjectAltNames) by RDN prefix, attribute values compared per RFC 5280 7.1 (RFC 4518
// preparation for ASCII values: case, string type and insignificant spaces ignored; a
// value this profile cannot prepare equals only an identical encoding and otherwise
// fails closed: outside a permitted subtree, inside an excluded one; decision 0046).
// No budget here (verify_chain applies max_name_comparisons). A constraint of another
// type is unsupported_name_constraint
// when the certificate has a subjectAltName of that type, and otherwise has nothing to
// constrain. The subject's common name is not a DNS name here.
[[nodiscard]] result<void> check_name_constraints(const certificate& ca,
                                                  const certificate& subject);

// The checks of the peer's own certificate that no other certificate can change, which
// verify_chain makes first: its dates, its usages, its key and its name. When these are good
// and verify_chain fails, the failure is about the path, and another anchor may mend it.
[[nodiscard]] result<void> check_leaf(const certificate& leaf, der::seconds now,
                                      const reference_identity& identity,
                                      const verify_options& options = {});

// Validates `peer_chain` (DER certificates, the leaf first, as TLS sends them) against
// `anchors` (parsed with parse_trust_anchor) at `now` (seconds since the Unix epoch, UTC)
// for `identity`. Up to MaxPeerCerts certificates (more is too_many_certificates). The leaf
// must parse; an intermediate that does not is left out of the search (it cannot be in a
// path). The result names the path found, or the error of the deepest attempt
// (unknown_issuer when no issuer was found at all). With an error, `*out_failed_at` is the
// number of the peer's certificate that it is about, from 0, or peer_chain.size() when it is
// about an anchor.
//
// A `verifier` that is a distrusting_verifier is asked about each certificate of the peer. A
// path holds none that it distrusts, and another path is taken when there is one. When there
// is none, and the names lead from the leaf to a distrusted one, the error is `distrusted` and
// about the nearest such certificate, whatever else is wrong above the leaf. The anchors are
// the caller's to choose: it is not asked about them.
template <std::size_t MaxPeerCerts = 8, signature_verifier V>
[[nodiscard]] result<verified_path<MaxPeerCerts>>
verify_chain(std::span<const bytes> peer_chain, std::span<const certificate> anchors,
             der::seconds now, const reference_identity& identity, V& verifier,
             const verify_options& options = {}, std::size_t* out_failed_at = nullptr) {
  static_assert(MaxPeerCerts >= 1 && MaxPeerCerts <= 255);
  if (out_failed_at != nullptr)
    *out_failed_at = 0;
  if (peer_chain.empty())
    return std::unexpected(error::truncated);
  if (peer_chain.size() > MaxPeerCerts)
    return std::unexpected(error::too_many_certificates);
  std::array<certificate, MaxPeerCerts> certs;
  std::array<bool, MaxPeerCerts> usable{};
  [[maybe_unused]] std::array<bool, MaxPeerCerts> distrusted{};
  for (std::size_t i = 0; i < peer_chain.size(); ++i) {
    auto c = parse(peer_chain[i], options.limits);
    if (!c) {
      if (i == 0)
        return std::unexpected(c.error());
      continue;
    }
    certs[i] = *c;
    usable[i] = true;
    if constexpr (distrusting_verifier<V>) {
      distrusted[i] = verifier.distrusts(certs[i]);
      if (distrusted[0])
        return std::unexpected(error::distrusted);
      usable[i] = !distrusted[i];
    }
  }
  verified_path<MaxPeerCerts> out;
  const detail::search_input in{
      std::span<const certificate>(certs).first(peer_chain.size()),
      std::span<const bool>(usable).first(peer_chain.size()), anchors, now, &identity, &options,
      [](void* ctx, signature_algorithm a, const public_key_view& k, bytes m, bytes s) {
        return static_cast<V*>(ctx)->verify(a, k, m, s);
      },
      // V keeps the const of a const verifier.
      const_cast<void*>(static_cast<const void*>(&verifier))};
  if (auto r = detail::verify(in, out.peer_index, out.length, out.anchor); !r) {
    if (out_failed_at != nullptr)
      *out_failed_at = out.length;
    if constexpr (distrusting_verifier<V>) {
      // Is a distrusted one in the way? By the names alone, nearest first: `queue` holds the
      // certificates that they lead to.
      if (!check_leaf(certs[0], now, identity, options))
        return std::unexpected(r.error());
      std::array<std::size_t, MaxPeerCerts> queue{};
      std::array<bool, MaxPeerCerts> queued{true};
      std::size_t end = 1;
      for (std::size_t next = 0; next < end; ++next) {
        for (std::size_t i = 1; i < peer_chain.size(); ++i) {
          if (queued[i] || !(usable[i] || distrusted[i]) ||
              !der::equal(certs[queue[next]].issuer, certs[i].subject))
            continue;
          if (distrusted[i]) {
            if (out_failed_at != nullptr)
              *out_failed_at = i;
            return std::unexpected(error::distrusted);
          }
          queued[i] = true;
          queue[end++] = i;
        }
      }
    }
    return std::unexpected(r.error());
  }
  return out;
}

} // namespace vtr::x509
