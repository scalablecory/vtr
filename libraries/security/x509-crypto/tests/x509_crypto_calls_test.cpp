// The calls that answer one question each: verify_chain_for over x509's generated chains,
// signed_by over documents that OpenSSL signed (tools/x509-certs/documents.py), and
// own_certificate with its fingerprint.
#include "support.hpp"
#include <algorithm>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/error.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/x509-crypto/chain.hpp>
#include <vtr/x509-crypto/own_certificate.hpp>
#include <vtr/x509-crypto/signed_by.hpp>
#include <vtr/x509/pem.hpp>

using namespace vtr;
using namespace std::chrono_literals;
using x509::testing::der_of;
using x509_crypto::fingerprint;
using x509_crypto::own_certificate;
using x509_crypto::signature_refusal;
using x509_crypto::signed_by;
using x509_crypto::verify_chain_for;

namespace {

const std::chrono::sys_seconds june{std::chrono::seconds(x509::testing::now)};

// The answer as "ok" or "ERROR AT".
template <std::uint32_t Algorithms = x509_crypto::algorithms::all>
std::string judge(std::string_view host, std::initializer_list<const char*> sent,
                  const char* root = "root", x509_crypto::judged_at when = june) {
  std::vector<x509::bytes> chain;
  for (const char* name : sent)
    chain.push_back(der_of(name));
  const auto trusted = x509::parse_trust_anchor(der_of(root));
  REQUIRE(trusted.has_value());
  const auto answer = verify_chain_for<Algorithms>(host, chain, {&*trusted, 1}, when);
  return answer
             ? "ok"
             : std::string(to_string(answer.error().why)) + " " + std::to_string(answer.error().at);
}

std::string document(const std::string& name) {
  const auto bytes = x509::testing::read_file(std::string(VTR_X509_DOCUMENTS) + "/" + name);
  REQUIRE(!bytes.empty());
  return std::string(x509::der::as_chars(bytes));
}

// signed_by for the certificate NAME.pem, as "yes" or the refusal's name.
std::string answer_of(const std::string& name, std::string_view text, std::string_view signature) {
  const auto list = x509::read_pem(document(name + ".pem"));
  REQUIRE(list.has_value());
  const auto answer = signed_by(list->certificates()[0], text, signature);
  if (answer)
    return "yes";
  switch (answer.error()) {
  case signature_refusal::not_signed:
    return "not_signed";
  case signature_refusal::not_for_signing:
    return "not_for_signing";
  case signature_refusal::unsupported_key:
    return "unsupported_key";
  }
  return "?";
}

// Counts up from 1; says no from the draw `good` on.
struct counting {
  std::size_t good = ~std::size_t{0};
  std::size_t draws = 0;
  std::uint8_t next = 1;
  [[nodiscard]] bool fill(std::span<std::byte> out) noexcept {
    for (std::byte& b : out)
      b = static_cast<std::byte>(next++);
    return draws++ < good;
  }
};

} // namespace

TEST_CASE("verify_chain_for believes a chain for its name and its time") {
  CHECK_EQ(judge("example.com", {"leaf", "ica"}), "ok");
  CHECK_EQ(judge("WWW.example.com", {"leaf", "ica"}), "ok");
  CHECK_EQ(judge("192.0.2.5", {"ncleaf_ok", "nc_ip_permitted"}), "ok");
}

TEST_CASE("verify_chain_for says why it refuses, and which certificate it is about") {
  CHECK_EQ(judge("example.org", {"leaf", "ica"}), "host_mismatch 0");
  CHECK_EQ(judge("example.com", {"leaf"}), "unknown_issuer 0");
  CHECK_EQ(judge("example.com", {"leaf", "ica_expired"}), "expired 1");
  CHECK_EQ(judge("example.com", {"leaf", "ica"}, "root_expired"), "expired 2");
  CHECK_EQ(judge("example.com", {"leaf_wrong_signer", "ica"}), "bad_signature 0");
  CHECK_EQ(judge("example.com", {}), "truncated 0");
  CHECK_EQ(judge("example.com", {"leaf", "ica", "ica", "ica", "ica", "ica", "ica", "ica", "ica"}),
           "too_many_certificates 0");
}

TEST_CASE("verify_chain_for refuses a host that is no name, and checks nothing without one") {
  for (const char* host : {"", "example.com:443", "https://example.com", "*.example.com"})
    CHECK_EQ(judge(host, {"leaf", "ica"}), "bad_reference_identity 0");
}

TEST_CASE("verify_chain_for judges at the time that it is given, in any unit of whole seconds") {
  const auto leaf = x509::parse(der_of("leaf"));
  REQUIRE(leaf.has_value());
  const std::chrono::sys_seconds last{std::chrono::seconds(leaf->not_after)};
  CHECK_EQ(judge("example.com", {"leaf", "ica"}, "root", last), "ok");
  CHECK_EQ(judge("example.com", {"leaf", "ica"}, "root", last + 1s), "expired 0");
  const std::chrono::sys_days day = std::chrono::floor<std::chrono::days>(june);
  CHECK_EQ(x509_crypto::judged_at(day).seconds(), x509::testing::now); // midnight
  CHECK_EQ(judge("example.com", {"leaf", "ica"}, "root", day), "ok");
  CHECK_EQ(judge("example.com", {"leaf", "ica"}, "root",
                 std::chrono::floor<std::chrono::hours>(june) - 24h * 3650),
           "not_yet_valid 0");
}

TEST_CASE("verify_chain_for without an algorithm refuses what needs it") {
  using namespace x509_crypto::algorithms;
  CHECK_EQ(judge<ecdsa_p256>("example.com", {"leaf", "ica"}), "ok");
  CHECK_EQ(judge<ed25519 | rsa_pss>("example.com", {"leaf", "ica"}), "bad_signature 0");

  // With a whole list the same.
  x509::certificate_list trusted;
  REQUIRE(trusted.add(der_of("root")).has_value());
  const x509::bytes sent[] = {der_of("leaf"), der_of("ica")};
  CHECK(verify_chain_for<ecdsa_p256>("example.com", sent, trusted, june).has_value());
  const auto without = verify_chain_for<ed25519 | rsa_pss>("example.com", sent, trusted, june);
  REQUIRE(!without);
  CHECK(without.error() == x509_crypto::chain_error{x509::error::bad_signature, 0});
}

TEST_CASE("verify_chain_for with a whole list refuses what its system distrusts") {
  struct system : x509::system_trust {
    x509::bytes refused;
    explicit system(const char* name) : refused(der_of(name)) {}
    [[nodiscard]] bool distrusts(const x509::certificate& cert) const noexcept override {
      return x509::der::equal(cert.der, refused);
    }
  };
  const auto with = [](const char* refused) {
    x509::certificate_list trusted;
    REQUIRE(trusted.add(der_of("root")).has_value());
    if (refused != nullptr)
      trusted.keep(std::make_unique<system>(refused));
    const x509::bytes sent[] = {der_of("leaf"), der_of("ica")};
    const auto answer = verify_chain_for("example.com", sent, trusted, june);
    // The certificates alone do not say it.
    CHECK(verify_chain_for("example.com", sent, trusted.certificates(), june).has_value());
    return answer ? "ok"
                  : std::string(to_string(answer.error().why)) + " " +
                        std::to_string(answer.error().at);
  };
  CHECK_EQ(with(nullptr), "ok");
  CHECK_EQ(with("root384"), "ok");
  CHECK_EQ(with("leaf"), "distrusted 0");
  CHECK_EQ(with("ica"), "distrusted 1");
}

TEST_CASE("verify_chain_for with a whole list heeds the date that an authority has") {
  const auto issued = x509::parse(der_of("leaf"))->not_before;
  const x509::bytes sent[] = {der_of("leaf"), der_of("ica")};
  const auto until = [&](std::int64_t date) {
    x509::certificate_list trusted;
    REQUIRE(trusted.add(der_of("root"), date).has_value());
    const auto answer = verify_chain_for("example.com", sent, trusted, june);
    // The certificates alone hold no authority that has a date.
    CHECK(!verify_chain_for("example.com", sent, trusted.certificates(), june).has_value());
    CHECK(verify_chain_for("example.com", {}, trusted, june).error().why == x509::error::truncated);
    return answer ? "ok" : std::string(to_string(answer.error().why));
  };
  CHECK_EQ(until(issued), "ok");
  CHECK_EQ(until(issued - 1), "unknown_issuer");
}

TEST_CASE("a time in milliseconds or of another clock is none at which to judge") {
  using x509_crypto::whole_seconds_since_1970;
  CHECK(whole_seconds_since_1970<std::chrono::sys_seconds>);
  CHECK(whole_seconds_since_1970<std::chrono::sys_days>);
  CHECK(!whole_seconds_since_1970<std::chrono::system_clock::time_point>);
  CHECK(!whole_seconds_since_1970<std::chrono::sys_time<std::chrono::milliseconds>>);
  CHECK(!whole_seconds_since_1970<
        std::chrono::time_point<std::chrono::steady_clock, std::chrono::seconds>>);
  CHECK(!whole_seconds_since_1970<std::chrono::local_seconds>);
  CHECK(!whole_seconds_since_1970<std::int64_t>);
}

TEST_CASE("a bare count of seconds is a time only by its name") {
  using x509_crypto::judged_at;
  const std::chrono::sys_seconds time(std::chrono::seconds(1'800'000'000));
  CHECK_EQ(judged_at::seconds_since_1970(1'800'000'000).seconds(), judged_at(time).seconds());
  CHECK(!std::constructible_from<judged_at, std::int64_t>);
}

TEST_CASE("signed_by takes what OpenSSL signed, for a key of each kind") {
  const std::string bill = document("bill.txt");
  for (const char* kind : {"p256", "p384", "ed25519", "rsa"}) {
    const std::string signature = document(std::string(kind) + ".sig");
    CHECK_EQ(answer_of(kind, bill, signature), "yes");
    CHECK_EQ(answer_of(kind, bill + " ", signature), "not_signed");
    CHECK_EQ(answer_of(kind, bill, signature.substr(1)), "not_signed");
    CHECK_EQ(answer_of(kind, bill, ""), "not_signed");
    std::string changed = signature;
    changed[changed.size() / 2] ^= 1;
    CHECK_EQ(answer_of(kind, bill, changed), "not_signed");
  }
  CHECK_EQ(answer_of("rsa", bill, document("p256.sig")), "not_signed");
}

TEST_CASE("signed_by looks at both lists of a certificate, each by itself") {
  const std::string bill = document("bill.txt"), signature = document("p256.sig");
  const auto for_purpose = [&](const char* name) {
    return answer_of(std::string("p256_") + name, bill, signature);
  };
  // Of purposes: documents or any, wherever it stands in the list.
  CHECK_EQ(for_purpose("documents"), "yes");
  CHECK_EQ(for_purpose("documents_critical"), "yes");
  CHECK_EQ(for_purpose("documents_last"), "yes");
  CHECK_EQ(for_purpose("any"), "yes");
  CHECK_EQ(for_purpose("server"), "not_for_signing");
  // Of uses.
  CHECK_EQ(for_purpose("signs"), "yes");
  CHECK_EQ(for_purpose("non_repudiation"), "yes");
  CHECK_EQ(for_purpose("encrypts"), "not_for_signing");
  // Both: neither makes up for the other.
  CHECK_EQ(for_purpose("server_signs"), "not_for_signing");
  CHECK_EQ(for_purpose("encrypts_documents"), "not_for_signing");
  // The purpose is said also when the signature is another's.
  CHECK_EQ(answer_of("p256_server", bill, "x"), "not_for_signing");
}

TEST_CASE("signed_by says that it cannot check a key, and does not call the text unsigned") {
  const auto strange = x509::parse(der_of("key_rsa1024"));
  REQUIRE(strange.has_value());
  REQUIRE(strange->key.algorithm == x509::key_algorithm::unsupported);
  const auto answer = signed_by(*strange, "text", "signature");
  REQUIRE(!answer);
  CHECK(answer.error() == signature_refusal::unsupported_key);

  const auto list = x509::read_pem(document("rsa.pem"));
  REQUIRE(list.has_value());
  const auto left_out = signed_by<x509_crypto::algorithms::ecdsa_p256>(
      list->certificates()[0], document("bill.txt"), document("rsa.sig"));
  REQUIRE(!left_out);
  CHECK(left_out.error() == signature_refusal::unsupported_key);
}

TEST_CASE("each refusal of signed_by has a sentence of its own") {
  const auto one = describe(signature_refusal::not_signed),
             two = describe(signature_refusal::not_for_signing),
             three = describe(signature_refusal::unsupported_key);
  CHECK(one != two && two != three && one != three);
  CHECK(std::ranges::min({one.size(), two.size(), three.size()}) > 20);
}

TEST_CASE("own_certificate is for its name, and signed with its key") {
  counting chance;
  const auto key = own_certificate::key::generate(chance);
  const own_certificate mine("heating.local", key, chance);
  const auto cert = x509::parse(mine.der());
  REQUIRE(cert.has_value());
  std::vector<std::string_view> names;
  for (const auto name : cert->dns_names())
    names.push_back(name);
  CHECK(names == std::vector<std::string_view>{"heating.local"});
  CHECK(!cert->is_ca);
  // Its own key signed it, and only one bit changed is noticed.
  const x509_crypto::verifier signatures;
  CHECK(signatures.verify(cert->sig_alg, cert->key, cert->tbs, cert->signature));
  std::vector<std::byte> forged(cert->tbs.begin(), cert->tbs.end());
  forged.back() ^= std::byte{1};
  CHECK(!signatures.verify(cert->sig_alg, cert->key, forged, cert->signature));
  // Kept and loaded, the key is the one in the certificate.
  const crypto::ecdsa_p256_sha256::signer again(own_certificate::key::from_bytes(key.view()));
  CHECK(std::ranges::equal(again.public_key(), cert->key.key));
}

TEST_CASE("own_certificate takes a name of 64 characters, and refuses a longer one or none") {
  counting chance;
  const auto key = own_certificate::key::generate(chance);
  const std::string longest = std::string(58, 'a') + ".local";
  REQUIRE(longest.size() == own_certificate::max_name);
  CHECK(x509::parse(own_certificate(longest, key, chance).der()).has_value());
  for (const std::string& name : {"a" + longest, std::string(), std::string("no host"),
                                  std::string("*.local"), std::string("192.168.1.5")}) {
    bool refused = false;
    try {
      const own_certificate none(name, key, chance);
    } catch (const invalid_argument& e) {
      refused = e.is(errc::invalid_argument);
    }
    CHECK(refused);
  }
}

TEST_CASE("own_certificate throws when chance fails, at the number and at the signature") {
  counting good;
  const auto key = own_certificate::key::generate(good);
  for (const std::size_t draws : {0, 1}) {
    counting bad{.good = draws};
    bool refused = false;
    try {
      const own_certificate none("heating.local", key, bad);
    } catch (const io_failure& e) {
      refused = e.is(crypto::error::entropy_failure);
    }
    CHECK(refused);
    CHECK_EQ(bad.draws, draws + 1);
  }
}

TEST_CASE("two certificates for one key and name differ, and a copy is the same one") {
  counting chance;
  const auto key = own_certificate::key::generate(chance);
  const own_certificate one("heating.local", key, chance), two("heating.local", key, chance);
  const own_certificate copy = one;
  CHECK(fingerprint(one.der()) != fingerprint(two.der()));
  CHECK(fingerprint(one.der()) == fingerprint(copy.der()));
}

TEST_CASE("a fingerprint reads as openssl x509 -fingerprint -sha256 prints it") {
  CHECK_EQ(fingerprint(der_of("root_ed25519")).view(),
           "72:AD:71:46:82:42:37:18:D7:34:0C:D5:21:57:4D:3A:18:E0:CC:C8:6D:93:97:71:6D:2E:8C:7A:"
           "69:1E:48:81");
  CHECK_EQ(fingerprint({}).view(),
           "E3:B0:C4:42:98:FC:1C:14:9A:FB:F4:C8:99:6F:B9:24:27:AE:41:E4:64:9B:93:4C:A4:95:99:1B:"
           "78:52:B8:55"); // of no bytes
}
