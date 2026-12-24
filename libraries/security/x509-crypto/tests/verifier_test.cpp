// The verifier over x509's generated certificates (tools/x509-certs/generate.py): every
// signature algorithm of the profile, ECDSA with the other curve's hash, and what must be
// refused (another key, a changed byte of the signed part or of the signature, another
// algorithm than the one signed with, a key that cannot make the algorithm). Each result
// is cross-checked with OpenSSL's libcrypto when it is found.
#include "support.hpp"
#include <algorithm>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/x509-crypto/verifier.hpp>
#include <vtr/x509/path.hpp>

using namespace vtr;
using namespace vtr::x509;
using namespace vtr::x509::testing;

namespace {

struct pair {
  const char* issuer;
  const char* subject;
};

// Every signature algorithm and key of the profile; each subject is signed by the issuer.
const pair signed_pairs[] = {
    {"root", "ica"},                  // ecdsa-with-SHA256, P-256
    {"ica", "leaf"},                  //
    {"root384", "leaf384"},           // ecdsa-with-SHA384, P-384
    {"root384", "root_cross"},        //
    {"root384", "leaf_p384_sha256"},  // ecdsa-with-SHA256 under a P-384 key
    {"ica", "leaf_p256_sha384"},      // ecdsa-with-SHA384 under a P-256 key
    {"root_rsa", "leaf_rsa256"},      // sha256WithRSAEncryption
    {"root_rsa", "leaf_rsa384"},      //
    {"root_rsa", "leaf_rsa512"},      //
    {"root_rsa", "leaf_pss256"},      // RSASSA-PSS, SHA-256, salt 32
    {"root_rsa", "leaf_pss384"},      //
    {"root_rsa", "leaf_pss512"},      //
    {"root_ed25519", "leaf_ed25519"}, // Ed25519
    {"ica", "leaf_rsa_key"},          // an RSA key signed by a P-256 CA
};

certificate parsed(const char* name) {
  auto c = parse_trust_anchor(der_of(name));
  REQUIRE(c.has_value());
  return *c;
}

// The verifier's answer, which OpenSSL must give too when it is there. (OpenSSL's
// verifier picks the scheme from the key, so it is asked only about an algorithm the key
// can make: an ECDSA signature "checked as" PKCS#1 with the same hash is ECDSA to it.)
bool check(signature_algorithm alg, const public_key_view& key, bytes message, bytes sig) {
  const bool ok = x509_crypto::verifier{}.verify(alg, key, message, sig);
  if (have_openssl && compatible(alg, key.algorithm)) {
    openssl_verifier o;
    CHECK_EQ(o.verify(alg, key, message, sig), ok);
  }
  return ok;
}

} // namespace

TEST_CASE("x509-crypto: every signature algorithm of the profile verifies") {
  for (const auto& p : signed_pairs) {
    const auto issuer = parsed(p.issuer), subject = parsed(p.subject);
    REQUIRE(subject.sig_alg != signature_algorithm::unsupported);
    const bool ok = check(subject.sig_alg, issuer.key, subject.tbs, subject.signature);
    if (!ok)
      std::printf("  %s by %s: refused\n", p.subject, p.issuer);
    CHECK(ok);
  }
}

TEST_CASE("x509-crypto: another key's signature is refused") {
  const auto ica = parsed("ica"), root = parsed("root"), leaf = parsed("leaf");
  const auto wrong = parsed("leaf_wrong_signer");
  CHECK(!check(wrong.sig_alg, ica.key, wrong.tbs, wrong.signature));
  CHECK(!check(leaf.sig_alg, root.key, leaf.tbs, leaf.signature));
  // An RSA certificate's signature under another RSA key: the root's modulus with one
  // low byte changed (still odd). Its SubjectPublicKeyInfo is the root's, which OpenSSL
  // would read, so this one is vtr::crypto's alone.
  const auto root_rsa = parsed("root_rsa"), rsa256 = parsed("leaf_rsa256");
  CHECK(check(rsa256.sig_alg, root_rsa.key, rsa256.tbs, rsa256.signature));
  std::vector<std::byte> other(root_rsa.key.rsa_modulus.begin(), root_rsa.key.rsa_modulus.end());
  other[other.size() - 2] ^= std::byte{0x10};
  public_key_view other_key = root_rsa.key;
  other_key.rsa_modulus = other;
  CHECK(!x509_crypto::verifier{}.verify(rsa256.sig_alg, other_key, rsa256.tbs, rsa256.signature));
  const auto pss = parsed("leaf_pss256");
  CHECK(!x509_crypto::verifier{}.verify(pss.sig_alg, other_key, pss.tbs, pss.signature));
}

TEST_CASE("x509-crypto: a changed byte of the signed part or of the signature is refused") {
  for (const auto& p : signed_pairs) {
    const auto issuer = parsed(p.issuer), subject = parsed(p.subject);
    for (std::size_t at : {std::size_t{0}, subject.tbs.size() / 2, subject.tbs.size() - 1}) {
      std::vector<std::byte> tbs(subject.tbs.begin(), subject.tbs.end());
      tbs[at] ^= std::byte{0x01};
      CHECK(!check(subject.sig_alg, issuer.key, tbs, subject.signature));
    }
    for (std::size_t at :
         {std::size_t{0}, subject.signature.size() / 2, subject.signature.size() - 1}) {
      std::vector<std::byte> sig(subject.signature.begin(), subject.signature.end());
      sig[at] ^= std::byte{0x80};
      CHECK(!check(subject.sig_alg, issuer.key, subject.tbs, sig));
    }
    // Truncated and extended signatures.
    CHECK(!check(subject.sig_alg, issuer.key, subject.tbs,
                 subject.signature.first(subject.signature.size() - 1)));
    std::vector<std::byte> longer(subject.signature.begin(), subject.signature.end());
    longer.push_back(std::byte{0});
    CHECK(!check(subject.sig_alg, issuer.key, subject.tbs, longer));
  }
}

TEST_CASE("x509-crypto: a signature checked as another algorithm is refused") {
  using sa = signature_algorithm;
  const sa all[] = {sa::ecdsa_sha256,     sa::ecdsa_sha384,     sa::ed25519,
                    sa::rsa_pkcs1_sha256, sa::rsa_pkcs1_sha384, sa::rsa_pkcs1_sha512,
                    sa::rsa_pss_sha256,   sa::rsa_pss_sha384,   sa::rsa_pss_sha512,
                    sa::unsupported};
  for (const auto& p : signed_pairs) {
    const auto issuer = parsed(p.issuer), subject = parsed(p.subject);
    for (sa a : all) {
      const bool ok = check(a, issuer.key, subject.tbs, subject.signature);
      CHECK_EQ(ok, a == subject.sig_alg);
    }
  }
  // A key that cannot make the algorithm: refused before any arithmetic, even when its
  // octets would verify as the other algorithm's key (an Ed25519 key labelled P-256).
  public_key_view none;
  CHECK(!x509_crypto::verifier{}.verify(sa::ecdsa_sha256, none, {}, {}));
  const auto ed_root = parsed("root_ed25519"), ed_leaf = parsed("leaf_ed25519");
  REQUIRE(x509_crypto::verifier{}.verify(sa::ed25519, ed_root.key, ed_leaf.tbs, ed_leaf.signature));
  public_key_view mislabelled = ed_root.key;
  mislabelled.algorithm = key_algorithm::ec_p256;
  CHECK(!x509_crypto::verifier{}.verify(sa::ed25519, mislabelled, ed_leaf.tbs, ed_leaf.signature));
}

// Under an Ed25519 key of small order, such as 32 zeros, a signature with R the identity
// and S = 0 fits about one message in four or eight without any private key.
TEST_CASE("x509-crypto: no chain ends at an anchor whose Ed25519 key was never filled in") {
  const auto patched = [](const certificate& c, bytes part, std::byte first) {
    std::vector<std::byte> der(c.der.begin(), c.der.end());
    const auto at = der.begin() + (part.data() - c.der.data());
    std::fill(at, at + static_cast<std::ptrdiff_t>(part.size()), std::byte{0});
    *at = first;
    return der;
  };
  const auto root = parsed("root_ed25519"), leaf = parsed("leaf_ed25519");
  const auto root_der = patched(root, root.key.key, std::byte{0});
  const auto anchor = parse_trust_anchor(root_der);
  REQUIRE(anchor.has_value());
  const auto id = reference_identity::from_host("www.example.com");
  REQUIRE(id.has_value());
  x509_crypto::verifier v;
  const bytes sound[] = {leaf.der};
  REQUIRE(verify_chain(sound, std::span(&root, 1), now, *id, v).has_value());

  auto forged = patched(leaf, leaf.signature, std::byte{1});
  const std::size_t serial =
      static_cast<std::size_t>(leaf.serial.data() - leaf.der.data()) + leaf.serial.size() - 1;
  int accepted = 0;
  for (unsigned i = 1; i < 256; ++i) {
    forged[serial] = static_cast<std::byte>(i);
    const bytes chain[] = {forged};
    const auto r = verify_chain(chain, std::span(&*anchor, 1), now, *id, v);
    accepted += r.has_value();
    if (!r)
      CHECK_EQ(r.error(), error::bad_signature);
  }
  CHECK_EQ(accepted, 0);
}

TEST_CASE("x509-crypto: a verifier built for P-256 verifies nothing else") {
  using p256 = x509_crypto::basic_verifier<x509_crypto::algorithms::ecdsa_p256>;
  static_assert(signature_verifier<p256>);
  for (const auto& p : signed_pairs) {
    const auto issuer = parsed(p.issuer), subject = parsed(p.subject);
    const bool ok = p256{}.verify(subject.sig_alg, issuer.key, subject.tbs, subject.signature);
    CHECK_EQ(ok, issuer.key.algorithm == key_algorithm::ec_p256);
  }
}

// surveys/x509.md row 81: x509 parses an EC point for its form and length only (it has no
// curve arithmetic); the verifier refuses a point that is not on the key's curve, before
// any signature arithmetic (crypto's "point decoding refuses ... off-curve" proves the
// check itself).
TEST_CASE("x509-crypto: a public key off its curve is refused (survey 81)") {
  const struct {
    const char* issuer;
    const char* subject;
  } ec_pairs[] = {{"ica", "leaf"}, {"root384", "leaf384"}};
  for (const auto& p : ec_pairs) {
    const auto issuer = parsed(p.issuer), subject = parsed(p.subject);
    REQUIRE(x509_crypto::verifier{}.verify(subject.sig_alg, issuer.key, subject.tbs,
                                           subject.signature));
    const std::size_t coord = (issuer.key.key.size() - 1) / 2;
    auto refused = [&](std::vector<std::byte> point) {
      public_key_view k = issuer.key;
      k.key = point;
      return !x509_crypto::verifier{}.verify(subject.sig_alg, k, subject.tbs, subject.signature);
    };
    std::vector<std::byte> y_changed(issuer.key.key.begin(), issuer.key.key.end());
    y_changed.back() ^= std::byte{0x01};
    CHECK(refused(y_changed));
    std::vector<std::byte> zero(issuer.key.key.size(), std::byte{0});
    zero[0] = std::byte{4};
    CHECK(refused(zero));
    std::vector<std::byte> x_past_p(issuer.key.key.begin(), issuer.key.key.end());
    for (std::size_t i = 1; i <= coord; ++i)
      x_past_p[i] = std::byte{0xff};
    CHECK(refused(x_past_p));
  }
}
