// A device in the cellar makes its own certificate, and a laptop that has seen it once knows
// it again.
#include "own_certificate.hpp"
#include <format>
#include <print>
#include <string>
#include <vtr/crypto/secret.hpp>
#include <vtr/random/entropy.hpp>

// guide: use
// What the device shows on its display, and a browser among the certificate's details.
std::string fingerprint(std::span<const std::byte> certificate) {
  std::string text;
  for (const std::byte b : crypto::sha256::hash(certificate))
    text += std::format("{}{:02X}", text.empty() ? "" : ":", std::to_integer<int>(b));
  return text;
}

int main() {
  system_entropy source;
  auto chance = crypto::hmac_drbg::instantiate({.entropy = vtr::random::entropy_ref(source)});
  crypto::secret<32> stored; // the private key: keep it, and the certificate with it
  if (!chance || !source.fill(stored.view()))
    return 1;
  const auto key = signer::from_private(stored.view());
  if (!key) // one time in four billion: draw again
    return 1;
  const auto mine = own_certificate(*key, *chance, "heating.local");
  if (mine.empty())
    return 1;
  std::println("SHA-256 {}", fingerprint(mine));

  // The laptop kept this at the first visit, after somebody had compared it.
  const std::string known = fingerprint(mine);
  const auto other = signer::generate(*chance);
  if (!other)
    return 1;
  const auto false_one = own_certificate(*other, *chance, "heating.local");
  const auto say = [&](std::string_view who, std::span<const std::byte> shown) {
    std::println("{}: {}", who, fingerprint(shown) == known ? "the known certificate" : "STRANGER");
  };
  say("the device", mine);
  say("another of that name", false_one);
}
// guide: end
