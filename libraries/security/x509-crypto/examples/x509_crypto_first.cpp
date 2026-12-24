// Is this certificate really signed by somebody I trust? One bit of it is changed to see.
#include "chain.hpp" // certificates made for this example: leaf(), intermediate(), root()
#include <print>
#include <vector>
#include <vtr/x509-crypto/verifier.hpp>
#include <vtr/x509/path.hpp>

namespace x509 = vtr::x509;

int main() {
  const auto root = x509::parse_trust_anchor(x509::example::root()); // whom you believe
  const auto wanted = x509::reference_identity::from_host("www.example.com");
  if (!root || !wanted)
    return 1;

  // Every algorithm: vtr::x509_crypto::verifier. This program needs one, and links no other.
  using namespace vtr::x509_crypto;
  basic_verifier<algorithms::ecdsa_p256> signatures;

  const auto check = [&](x509::bytes server) {
    const x509::bytes sent[] = {server, x509::example::intermediate()};
    const auto now = x509::example::now; // a program asks its clock
    const auto path = x509::verify_chain(sent, std::span(&*root, 1), now, *wanted, signatures);
    return path ? "trusted" : x509::to_string(path.error());
  };
  std::println("as the server sent it: {}", check(x509::example::leaf()));
  const auto leaf = x509::example::leaf();
  std::vector<std::byte> forged(leaf.begin(), leaf.end());
  forged[15] ^= std::byte{1}; // in its serial number
  std::println("with one bit changed: {}", check(forged));
}
