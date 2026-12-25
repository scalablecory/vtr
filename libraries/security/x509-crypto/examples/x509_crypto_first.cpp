// Is this certificate really signed by somebody I trust? One bit of it is changed to see.
#include "chain.hpp" // certificates made for this example: leaf(), intermediate(), root()
#include <chrono>
#include <print>
#include <vector>
#include <vtr/x509-crypto/chain.hpp>

namespace x509 = vtr::x509;
namespace x509_crypto = vtr::x509_crypto;
using namespace std::chrono;

int main() {
  const auto root = x509::parse_trust_anchor(x509::example::root()); // whom you believe
  if (!root)
    return 1;
  const auto check = [&](x509::bytes server) {
    const x509::bytes sent[] = {server, x509::example::intermediate()};
    const sys_days now = 2026y / December / 24; // a program asks its clock
    // Every algorithm, without the <...>. This program needs one, and links no other.
    const auto answer = x509_crypto::verify_chain_for<x509_crypto::algorithms::ecdsa_p256>(
        "www.example.com", sent, {&*root, 1}, now);
    return answer ? "good" : x509::to_string(answer.error().why);
  };
  std::println("as the server sent it: {}", check(x509::example::leaf()));
  const auto leaf = x509::example::leaf();
  std::vector<std::byte> forged(leaf.begin(), leaf.end());
  forged[15] ^= std::byte{1}; // in its serial number
  std::println("with one bit changed: {}", check(forged));
}
