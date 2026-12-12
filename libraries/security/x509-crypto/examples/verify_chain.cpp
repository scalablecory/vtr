// Standalone example: validate a server's chain (leaf and intermediate, ECDSA P-256) to a
// trust anchor with real signature checks on vtr::crypto, then show that a changed byte
// in the leaf's signed part is refused.
//
// The verifier is built for P-256 only (`basic_verifier<algorithms::ecdsa_p256>`), so
// this program links no RSA, Ed25519 or P-384 code (x509_crypto_footprint_p256 checks
// it); `x509_crypto::verifier` takes every algorithm of the profile.
#include <cstdio>
#include <vector>
#include <vtr/x509-crypto/verifier.hpp>
#include <vtr/x509/path.hpp>

#include "chain.hpp"

namespace {

using p256_verifier = vtr::x509_crypto::basic_verifier<vtr::x509_crypto::algorithms::ecdsa_p256>;

void report(const char* what, const vtr::x509::result<vtr::x509::verified_path<4>>& r) {
  if (r)
    std::printf("%s: valid, %zu certificates to anchor %zu\n", what, r->length, r->anchor);
  else
    std::printf("%s: refused, %.*s\n", what,
                static_cast<int>(vtr::x509::to_string(r.error()).size()),
                vtr::x509::to_string(r.error()).data());
}

} // namespace

int main() {
  using namespace vtr::x509;
  auto root = parse_trust_anchor(example::root());
  auto id = reference_identity::from_host("www.example.com");
  if (!root || !id)
    return 1;
  p256_verifier v;
  const bytes chain[] = {example::leaf(), example::intermediate()};
  auto good = verify_chain<4>(chain, std::span(&*root, 1), example::now, *id, v);
  report("as sent", good);

  // The leaf's serial number (inside the signed TBSCertificate) changed by one bit.
  std::vector<std::byte> leaf(example::leaf().begin(), example::leaf().end());
  leaf[15] ^= std::byte{1};
  const bytes tampered[] = {leaf, example::intermediate()};
  auto bad = verify_chain<4>(tampered, std::span(&*root, 1), example::now, *id, v);
  report("one bit changed", bad);
  return good.has_value() && !bad.has_value() && bad.error() == error::bad_signature ? 0 : 1;
}
