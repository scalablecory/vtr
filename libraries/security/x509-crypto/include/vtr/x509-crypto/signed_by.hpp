// Did the key of this certificate sign this text (decision 0242 item 10)?
//
// One way for each kind of key, the one that `openssl dgst -sha256 -sign key.pem` takes: ECDSA
// with SHA-256 for P-256, and RSA PKCS #1 v1.5 with SHA-256. For P-384 it is ECDSA with
// SHA-384, and for Ed25519 there is only one. TLS 1.3 never signs with PKCS #1 v1.5, so what
// an RSA server signs in a connection cannot be shown as its signature under a text.
//
// The certificate must be for that. Where it lists uses of its key (keyUsage), digital
// signatures or non-repudiation must be among them; where it lists purposes (extKeyUsage),
// document signing (RFC 9336) or any purpose. Each list is looked at by itself, and both must
// allow it (RFC 5280 4.2.1.12). Without a list everything is allowed.
//
// Not asked: whose certificate it is and whether that is true, whether it is still good or
// was withdrawn. The program has it from somewhere that it trusts, and never with the text.
#pragma once

#include <cstdint>
#include <expected>
#include <string_view>
#include <vtr/crypto/input.hpp>
#include <vtr/x509-crypto/verifier.hpp>

namespace vtr::x509_crypto {

// Why a text does not count as signed.
enum class signature_refusal : std::uint8_t {
  not_signed,      // the text, the key or the signature is another one
  not_for_signing, // the certificate is for something else, a web server for example
  unsupported_key, // nothing was checked: x509 or `Algorithms` does not have this kind of key
};

[[nodiscard]] constexpr std::string_view describe(signature_refusal why) noexcept {
  switch (why) {
  case signature_refusal::not_signed:
    return "NOT SIGNED with the key of this certificate";
  case signature_refusal::not_for_signing:
    return "this certificate is not for signing documents, so nothing was checked";
  case signature_refusal::unsupported_key:
    return "the key of this certificate is of a kind that cannot be checked here";
  }
  return "unknown";
}

namespace detail {

// Whether the certificate's extKeyUsage names document signing or any purpose. x509's parser
// keeps only the purposes that TLS needs, so this looks again.
[[nodiscard]] inline bool names_document_signing(const x509::certificate& cert) {
  namespace der = x509::der;
  auto tbs = der::reader(cert.tbs).enter(der::tag::sequence);
  while (tbs && !tbs->empty()) {
    const auto field = tbs->next();
    if (!field)
      return false;
    if (field->tag != 0xa3) // [3] EXPLICIT Extensions
      continue;
    auto extensions = der::reader(field->content).enter(der::tag::sequence);
    while (extensions && !extensions->empty()) {
      auto extension = extensions->enter(der::tag::sequence);
      if (!extension)
        return false;
      const auto id = extension->oid();
      if (!id || !der::equal(*id, der::oid_bytes_v<0x55, 0x1d, 0x25>))
        continue;
      if (extension->peek() == der::tag::boolean && !extension->boolean())
        return false;
      const auto value = extension->octets();
      if (!value)
        return false;
      auto purposes = der::reader(*value).enter(der::tag::sequence);
      while (purposes && !purposes->empty()) {
        const auto purpose = purposes->oid();
        if (!purpose)
          return false;
        if (der::equal(*purpose, der::oid_bytes_v<0x2b, 6, 1, 5, 5, 7, 3, 36>) ||
            der::equal(*purpose, der::oid_bytes_v<0x55, 0x1d, 0x25, 0>))
          return true;
      }
      return false;
    }
    return false;
  }
  return false;
}

[[nodiscard]] inline bool is_for_signing(const x509::certificate& cert) {
  constexpr std::uint16_t either =
      x509::key_usage::digital_signature | x509::key_usage::non_repudiation;
  if (cert.has_key_usage && (cert.key_usage & either) == 0)
    return false;
  return !cert.has_eku || names_document_signing(cert);
}

} // namespace detail

// Whether the key of `cert`, as x509::parse or x509::read_pem gave it, signed `text`. ECDSA
// signatures are in DER, as certificates and OpenSSL have them. The arguments are read during
// the call only.
template <std::uint32_t Algorithms = algorithms::all>
[[nodiscard]] std::expected<void, signature_refusal>
signed_by(const x509::certificate& cert, crypto::input text, crypto::input signature) {
  using how = x509::signature_algorithm;
  how algorithm = how::unsupported;
  std::uint32_t needs = 0;
  switch (cert.key.algorithm) {
  case x509::key_algorithm::ec_p256:
    algorithm = how::ecdsa_sha256;
    needs = algorithms::ecdsa_p256;
    break;
  case x509::key_algorithm::ec_p384:
    algorithm = how::ecdsa_sha384;
    needs = algorithms::ecdsa_p384;
    break;
  case x509::key_algorithm::ed25519:
    algorithm = how::ed25519;
    needs = algorithms::ed25519;
    break;
  case x509::key_algorithm::rsa:
    algorithm = how::rsa_pkcs1_sha256;
    needs = algorithms::rsa_pkcs1;
    break;
  case x509::key_algorithm::unsupported:
    break;
  }
  if ((Algorithms & needs) == 0)
    return std::unexpected(signature_refusal::unsupported_key);
  if (!detail::is_for_signing(cert))
    return std::unexpected(signature_refusal::not_for_signing);
  if (!basic_verifier<Algorithms>().verify(algorithm, cert.key, text.view(), signature.view()))
    return std::unexpected(signature_refusal::not_signed);
  return {};
}

} // namespace vtr::x509_crypto
