// A device in the cellar makes its own certificate, and a laptop that has seen it once knows
// it again.
#include "own_certificate.hpp"
#include <format>
#include <print>
#include <string>
#include <vtr/random/entropy.hpp>

// guide: use
// What the device shows on its display, and a browser in its warning: compare them by eye.
std::string fingerprint(std::span<const std::byte> certificate) {
  std::string text;
  for (const std::byte b : crypto::sha256::hash(certificate))
    text += std::format("{}{:02X}", text.empty() ? "" : ":", std::to_integer<int>(b));
  return text;
}

int main() {
  system_entropy source;
  auto chance = crypto::hmac_drbg::instantiate({.entropy = vtr::random::entropy_ref(source)});
  if (!chance)
    return 1;
  const auto key = signer::generate(*chance);
  if (!key)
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
  std::println("the device: {}", fingerprint(mine) == known ? "known" : "STRANGER");
  std::println("another of that name: {}", fingerprint(false_one) == known ? "known" : "STRANGER");
}
// guide: end
