// A device in the cellar makes its own certificate, and a laptop that has seen it once knows
// it again.
#include <print>
#include <span>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/random/system.hpp>
#include <vtr/x509-crypto/own_certificate.hpp>

namespace x509_crypto = vtr::x509_crypto;

// guide: use
int main() try {
  vtr::random::system_source chance;
  // Once. Then keep both key.view() and mine.der(): another certificate is another device.
  const auto key = x509_crypto::own_certificate::key::generate(chance);
  const x509_crypto::own_certificate mine("heating.local", key, chance);
  // What the device shows on its display, and a browser among the certificate's details.
  std::println("SHA-256 {}", x509_crypto::fingerprint(mine.der()).view());

  // The laptop kept this at the first visit, after somebody had compared it.
  const auto known = x509_crypto::fingerprint(mine.der());
  const x509_crypto::own_certificate false_one(
      "heating.local", x509_crypto::own_certificate::key::generate(chance), chance);
  const auto say = [&](std::string_view who, std::span<const std::byte> shown) {
    const bool same = x509_crypto::fingerprint(shown) == known;
    std::println("{}: {}", who, same ? "the known certificate" : "STRANGER");
  };
  say("the device", mine.der());
  say("another of that name", false_one.der());
} catch (const vtr::failure& e) { // no random bytes: there is no key and no certificate
  std::println(stderr, "{}", e.what());
  return 1;
}
// guide: end
