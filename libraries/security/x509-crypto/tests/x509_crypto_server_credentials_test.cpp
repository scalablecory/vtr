// server_credentials over the texts that a person gives: a pair that belongs together, and each
// way in which two files do not. Every private key here is made in the test, from a seed.
#include "support.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/own_stack.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/x509-crypto/server_credentials.hpp>
#include <vtr/x509/der_writer.hpp>
#include <vtr/x509/issue.hpp>

using namespace vtr;
using x509::testing::der_of;
using x509::testing::now;
using x509::testing::pem_block;
using x509_crypto::chain_order;
using x509_crypto::credentials_refusal;
using x509_crypto::judged_at;
using x509_crypto::server_credentials;
using scheme = crypto::ecdsa_p256_sha256;
using secret_bytes = std::array<std::byte, 32>;

namespace {

constexpr x509::der::seconds a_day = 86400;
const judged_at today = judged_at::seconds_since_1970(now);

secret_bytes key_number(std::uint8_t n) {
  secret_bytes out;
  for (std::size_t i = 0; i < out.size(); ++i)
    out[i] = static_cast<std::byte>(n + 3 * i);
  return out;
}

scheme::signer signer_of(const secret_bytes& key) {
  const auto made = scheme::signer::from_private(key);
  REQUIRE(made.has_value());
  return *made;
}

// The key as PEM of the older form (RFC 5915), which names its curve.
std::string key_pem(const secret_bytes& key) {
  std::array<std::byte, 100> room;
  x509::der::writer w(room);
  const auto all = w.open(x509::der::tag::sequence);
  w.integer(1);
  w.octets(key);
  const auto curve = w.open(x509::der::tag::context_constructed(0));
  constexpr std::byte p256[] = {std::byte{0x2a}, std::byte{0x86}, std::byte{0x48}, std::byte{0xce},
                                std::byte{0x3d}, std::byte{3},    std::byte{1},    std::byte{7}};
  w.oid(p256);
  w.close(curve);
  w.close(all);
  return pem_block("EC PRIVATE KEY", w.written());
}

// A certificate for `host` and that key, good until `until`, in DER.
std::vector<std::byte> certificate(std::string_view host, const secret_bytes& key,
                                   x509::der::seconds until = now + 30 * a_day) {
  random::seeded_source chance(7);
  auto numbers = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(chance)});
  REQUIRE(numbers.has_value());
  const auto signer = signer_of(key);
  std::array<std::byte, x509::p256_spki_size> spki;
  x509::p256_spki(signer.public_key(), spki);
  const auto id = crypto::sha256::hash(signer.public_key());
  const std::array<std::byte, 16> serial{std::byte{1}};
  std::array<std::byte, 1000> room;
  const auto made = x509::issue(
      {.serial = serial,
       .common_name = host,
       .dns_name = host,
       .ip_addresses = {},
       .subject_key_id = std::span(id).first<20>(),
       .not_before = now - a_day,
       .not_after = until},
      spki, [&](x509::bytes text) { return signer.sign(*numbers, text); }, room);
  return {made.begin(), made.end()};
}
std::string text_of(std::span<const std::byte> der) { return pem_block("CERTIFICATE", der); }

const secret_bytes mine = key_number(5), other = key_number(9);
const std::string host = "shop.example";

// The certificate of "<whose>.example" as if "<by>.example" had signed it: the first name in it is
// its issuer's.
std::string signed_by(char by, char whose) {
  const std::string name = std::string(1, whose) + ".example";
  auto der = certificate(name, mine);
  const auto at = std::ranges::search(der, std::as_bytes(std::span(name)));
  REQUIRE(!at.empty());
  at.front() = static_cast<std::byte>(by);
  return text_of(der);
}

// The refusal of two texts, and that nothing is kept of them.
struct refusal {
  refusal(std::string_view chain, std::string_view key, std::optional<judged_at> when = today) {
    const auto all = std::make_unique<server_credentials>();
    const auto read = all->read(chain, key, when);
    REQUIRE(!read);
    why = read.error().why;
    in_key = read.error().in_key();
    line = read.error().line;
    text = read.error().text;
    CHECK(text.size() > 20);
    CHECK(all->chain().empty());
    CHECK(std::ranges::all_of(all->key(), [](std::byte b) { return b == std::byte{0}; }));
  }
  bool is(credentials_refusal wanted, bool about_key, std::size_t at = 1) const {
    return why == wanted && in_key == about_key && line == at;
  }
  credentials_refusal why;
  bool in_key;
  std::size_t line;
  std::string_view text;
};

} // namespace

TEST_CASE("a certificate and its key are taken, and what signed it comes behind it") {
  const auto own = certificate(host, mine);
  const auto all = std::make_unique<server_credentials>();
  CHECK(all->chain().empty());
  REQUIRE(all->read(text_of(own) + text_of(der_of("ica")), key_pem(mine), today).has_value());
  REQUIRE(all->chain().size() == 2);
  CHECK(std::ranges::equal(all->chain()[0], own));
  CHECK(std::ranges::equal(all->chain()[1], der_of("ica")));
  CHECK(std::ranges::equal(all->key(), mine));
  CHECK_EQ(all->leaf().not_after, now + 30 * a_day);
  CHECK(all->is_for(host));
  CHECK(!all->is_for("example"));
  CHECK(!all->is_for("not a host"));
  // Another pair takes its place.
  REQUIRE(all->read(text_of(certificate("b.example", other)), key_pem(other), today).has_value());
  CHECK_EQ(all->chain().size(), 1u);
  CHECK(all->is_for("b.example") && !all->is_for(host));
}

TEST_CASE("one file may have the certificates and the key") {
  const std::string both = text_of(certificate(host, mine)) + key_pem(mine);
  const auto all = std::make_unique<server_credentials>();
  CHECK(all->read(both, both, today).has_value());
}

TEST_CASE("a chain with a gap or in another order is told from a whole one") {
  using enum chain_order;
  const auto order = [&](const std::string& chain) {
    const auto all = std::make_unique<server_credentials>();
    REQUIRE(all->read(chain, key_pem(mine), today).has_value());
    return all->order();
  };
  // The server's own is a's, which b signed, whom c signed, whom d signed; d signed itself.
  const std::string a = signed_by('b', 'a'), b = signed_by('c', 'b'), c = signed_by('d', 'c'),
                    d = signed_by('d', 'd'), stranger = signed_by('z', 'y');
  for (const std::string& whole : {a + b, a + b + c, a + b + c + d, d})
    CHECK(order(whole) == in_a_row);
  for (const std::string& gap : {a, a + c, a + c + d, a + stranger})
    CHECK(order(gap) == lacks_signer);
  for (const std::string& mixed : {a + c + b, a + stranger + b, a + b + d, a + b + stranger,
                                   a + b + c + stranger, a + b + d + c, a + b + c + d + stranger})
    CHECK(order(mixed) == mixed_up);
  CHECK(std::make_unique<server_credentials>()->order() == in_a_row);
}

TEST_CASE("the two texts are refused for what they are, with the line") {
  using enum credentials_refusal;
  const std::string chain = text_of(certificate(host, mine)), key = key_pem(mine);
  CHECK(refusal("", key).is(certificate_text, false));
  CHECK(refusal("a\n" + key, chain).is(certificate_text, false, 2)); // the wrong way round
  CHECK(refusal(chain, "").is(key_text, true));
  CHECK(refusal(chain, "\n" + chain).is(key_text, true, 2));
  CHECK(refusal(chain, key_pem(secret_bytes{})).is(key_text, true)); // zero is no key
  CHECK(refusal(text_of(der_of("root_v1")), key).is(certificate_text, false));
}

TEST_CASE("a key that is not the first certificate's is refused, and says where it belongs") {
  using enum credentials_refusal;
  const std::string first = text_of(certificate(host, mine));
  const std::string second = text_of(certificate("b.example", other));
  CHECK(refusal(first, key_pem(other)).is(other_key, true));
  CHECK(refusal(second + first, key_pem(mine)).is(not_first, false));
  CHECK(refusal(text_of(der_of("ica")) + first, key_pem(mine)).is(not_first, false));
  CHECK(refusal(text_of(der_of("leaf_rsa_key")), key_pem(mine)).is(other_kind, false));
}

TEST_CASE("a certificate is good to its last second, and one that has ended is refused") {
  const std::string key = key_pem(mine);
  const auto until = [&](x509::der::seconds end, std::optional<judged_at> when) {
    const auto all = std::make_unique<server_credentials>();
    return all->read(text_of(certificate(host, mine, end)), key, when).has_value();
  };
  CHECK(until(now, today));
  CHECK(!until(now - 1, today));
  CHECK(refusal(text_of(certificate(host, mine, now - 1)), key)
            .is(credentials_refusal::ended, false));
  CHECK(until(now - 1, std::nullopt)); // where nobody knows the time
}

TEST_CASE("a chain has room for eight certificates, and not for nine") {
  std::string chain = text_of(certificate(host, mine));
  for (int i = 1; i < 8; ++i)
    chain += text_of(der_of("ica"));
  const auto all = std::make_unique<server_credentials>();
  REQUIRE(all->read(chain, key_pem(mine), today).has_value());
  CHECK_EQ(all->chain().size(), server_credentials::most_certificates);
  CHECK(refusal(chain + text_of(der_of("ica")), key_pem(mine)).why ==
        credentials_refusal::certificate_text);
}

#if defined(VTR_TESTING_OWN_STACK)
TEST_CASE("nothing of the key stays on the stack or in the object that goes") {
  const std::string good = text_of(certificate(host, mine)), key = key_pem(mine);
  const std::string bad = text_of(certificate(host, other));
  for (const std::string* chain : {&good, &bad}) {
    vtr::testing::own_stack stack;
    alignas(server_credentials) std::array<std::byte, sizeof(server_credentials)> room{};
    bool read = false;
    auto work = [&] {
      auto* const all = ::new (room.data()) server_credentials;
      read = all->read(*chain, key, today).has_value();
      all->~server_credentials();
    };
    stack.run(work);
    CHECK_EQ(read, chain == &good);
    CHECK(!stack.holds(std::span(mine).first(8)));
    CHECK(!stack.holds(std::span(mine).last(8)));
    CHECK(std::ranges::search(room, mine).empty());
  }
}
#endif
