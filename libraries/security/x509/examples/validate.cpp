// Standalone example: parse a trust anchor, validate a server's chain (leaf and
// intermediate) for a host name at a given time, and print what was found.
//
// x509 checks signatures through a verifier the caller supplies (a type with
// `bool verify(alg, key, message, signature)`); crypto's ECDSA, Ed25519 and RSA verifiers
// plug in there. This example's verifier only reports what it is asked and accepts, so it
// shows the path logic, not signature security: never use such a verifier for real.
#include <cstdio>
#include <vtr/x509/path.hpp>

#include "chain.hpp"

namespace {

struct reporting_verifier {
  bool verify(vtr::x509::signature_algorithm alg, const vtr::x509::public_key_view& key,
              vtr::x509::bytes message, vtr::x509::bytes signature) {
    std::printf("  verify: algorithm %d, key algorithm %d, %zu-byte message, %zu-byte "
                "signature\n",
                static_cast<int>(alg), static_cast<int>(key.algorithm), message.size(),
                signature.size());
    return true;
  }
};

} // namespace

int main() {
  using namespace vtr::x509;
  auto root = parse_trust_anchor(example::root());
  if (!root) {
    std::printf("root: %.*s\n", static_cast<int>(to_string(root.error()).size()),
                to_string(root.error()).data());
    return 1;
  }
  const bytes chain[] = {example::leaf(), example::intermediate()};
  reporting_verifier v;
  for (const char* host : {"www.example.com", "example.org"}) {
    auto id = reference_identity::from_host(host);
    if (!id)
      return 1;
    std::printf("%s:\n", host);
    auto r = verify_chain<4>(chain, std::span(&*root, 1), example::now, *id, v);
    if (r)
      std::printf("  valid: %zu certificates to anchor %zu\n", r->length, r->anchor);
    else
      std::printf("  refused: %.*s\n", static_cast<int>(to_string(r.error()).size()),
                  to_string(r.error()).data());
    if (r.has_value() != (host[0] == 'w'))
      return 1;
  }
  return 0;
}
