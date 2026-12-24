// A bill comes with a signature. The sender's certificate has been on file for years: was
// this bill signed with its key?
#include "own_certificate.hpp" // a key, and a certificate for it: x509's guide shows it
#include <print>
#include <string_view>
#include <vtr/random/entropy.hpp>
#include <vtr/x509-crypto/verifier.hpp>

// guide: check
std::span<const std::byte> bytes(std::string_view text) { return std::as_bytes(std::span(text)); }

// Whether the key in `sender` signed this text. The signature is what
// `openssl dgst -sha256 -sign` writes, for an RSA key or an elliptic one (ECDSA).
[[nodiscard]] bool signed_by(const x509::certificate& sender, std::string_view text,
                             x509::bytes signature) {
  const auto how = sender.key.algorithm == x509::key_algorithm::rsa
                       ? x509::signature_algorithm::rsa_pkcs1_sha256
                       : x509::signature_algorithm::ecdsa_sha256;
  vtr::x509_crypto::verifier signatures;
  return signatures.verify(how, sender.key, bytes(text), signature);
}
// guide: end

// guide: use
int check_bill(x509::bytes on_file, std::string_view bill, x509::bytes signature) {
  const auto sender = x509::parse(on_file); // looks into `on_file`: keep it
  if (!sender) { // your own file is damaged, or it is PEM: not the sender's fault
    std::println(stderr, "the certificate on file: {}", x509::to_string(sender.error()));
    return 2;
  }
  const bool good = signed_by(*sender, bill, signature);
  std::println("{}: {}", bill, good ? "signed" : "NOT SIGNED");
  return good ? 0 : 1;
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

  constexpr std::string_view bill = "To Ann Miller, bill 17 of 2026-12-24: a new tap, 80 euros";
  const auto signature = key->sign(*chance, bytes(bill));
  if (on_file.empty() || !signature)
    return 1;
  const bool right = check_bill(on_file, bill, signature->view()) == 0;
  const bool wrong =
      check_bill(on_file, "To Ann Miller, bill 17 of 2026-12-24: a new tap, 800 euros",
                 signature->view()) == 1;
  return right && wrong ? 0 : 1;
}
