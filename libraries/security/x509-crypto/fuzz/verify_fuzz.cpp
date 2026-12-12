// Fuzzes the verifier with attacker-chosen keys and signatures as certificates carry
// them. Input: two certificates, each a 16-bit big-endian length and that many DER bytes:
// the issuer (parsed as a trust anchor, so v1 too) and the subject. When both parse, the
// subject's signature is checked under the issuer's key, as path validation would; also
// with every signature algorithm against that key, so a key meets algorithms the parser
// would not pair it with. Nothing may crash or read out of bounds; a result is a bool.
#include <cstdint>
#include <span>
#include <vtr/x509-crypto/verifier.hpp>
#include <vtr/x509/certificate.hpp>

using namespace vtr::x509;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const auto in = std::as_bytes(std::span(data, size));
  bytes blobs[2];
  std::size_t p = 0;
  for (auto& b : blobs) {
    if (size - p < 2)
      return 0;
    const std::size_t len = (std::size_t{data[p]} << 8) | data[p + 1];
    p += 2;
    if (len > size - p)
      return 0;
    b = in.subspan(p, len);
    p += len;
  }
  const auto issuer = parse_trust_anchor(blobs[0]);
  const auto subject = parse(blobs[1]);
  if (!issuer || !subject)
    return 0;
  vtr::x509_crypto::verifier v;
  volatile bool sink = v.verify(subject->sig_alg, issuer->key, subject->tbs, subject->signature);
  for (int a = 0; a <= static_cast<int>(signature_algorithm::rsa_pss_sha512); ++a)
    sink = v.verify(static_cast<signature_algorithm>(a), issuer->key, subject->tbs,
                    subject->signature);
  static_cast<void>(sink);
  return 0;
}
