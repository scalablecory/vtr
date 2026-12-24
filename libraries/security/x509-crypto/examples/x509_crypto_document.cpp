// A bill comes with a signature. The sender's certificate has been on file for years: did
// that sender sign this bill?
#include "own_certificate.hpp" // a key, and a certificate for it: x509's guide shows it
#include <print>
#include <string_view>
#include <vtr/random/entropy.hpp>
#include <vtr/x509-crypto/verifier.hpp>

std::span<const std::byte> bytes(std::string_view text) { return std::as_bytes(std::span(text)); }

// guide: check
// `on_file` came from the sender himself, not with the bill. The signature is ECDSA with
// SHA-256 in DER, as `openssl dgst -sha256 -sign` writes it.
bool signed_by(x509::bytes on_file, std::string_view bill, x509::bytes signature) {
  const auto sender = x509::parse(on_file);
  constexpr vtr::x509_crypto::verifier signatures;
  return sender && signatures.verify(x509::signature_algorithm::ecdsa_sha256, sender->key,
                                     bytes(bill), signature);
}
// guide: end

int main() {
  system_entropy source;
  auto chance = crypto::hmac_drbg::instantiate({.entropy = vtr::random::entropy_ref(source)});
  if (!chance)
    return 1;
  const auto key = signer::generate(*chance);
  if (!key)
    return 1;
  const auto on_file = own_certificate(*key, *chance, "plumber.example");

  constexpr std::string_view bill = "A new tap: 80 euros";
  const auto signature = key->sign(*chance, bytes(bill));
  if (on_file.empty() || !signature)
    return 1;
  for (const std::string_view text : {bill, std::string_view("A new tap: 800 euros")})
    std::println("{}: {}", text,
                 signed_by(on_file, text, signature->view()) ? "signed" : "NOT SIGNED");
}
