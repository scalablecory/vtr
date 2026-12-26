// issue(): the self-signed leaf of decision 0108 item 18, read back by x509::parse field by
// field, signed with vtr::crypto's P-256 key and verified (cross-checked with OpenSSL where
// libcrypto is found), its refusals, and leaf_bound against what is written.
#include "support.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/x509/certificate.hpp>
#include <vtr/x509/hostname.hpp>
#include <vtr/x509/issue.hpp>

using namespace vtr::x509;
using vtr::x509::testing::checked_verifier;

namespace {

template <std::size_t N>
std::array<std::byte, N> filled(std::uint8_t first, std::uint8_t step) {
  std::array<std::byte, N> out{};
  for (std::size_t i = 0; i < N; ++i)
    out[i] = static_cast<std::byte>(first + i * step);
  return out;
}

const auto serial = filled<16>(0xc1, 3); // top bit set: issue clears it
const auto key_id = filled<20>(0x10, 1);
const std::array<std::byte, 4> v4 = {std::byte{192}, std::byte{0}, std::byte{2}, std::byte{7}};
const auto v6 = filled<16>(0x20, 1);
const std::span<const std::byte> addresses[] = {v4, v6};

// A point the parser accepts as P-256 (it checks the form, not the curve): the generator.
constexpr std::uint8_t generator[65] = {
    0x04, 0x6b, 0x17, 0xd1, 0xf2, 0xe1, 0x2c, 0x42, 0x47, 0xf8, 0xbc, 0xe6, 0xe5,
    0x63, 0xa4, 0x40, 0xf2, 0x77, 0x03, 0x7d, 0x81, 0x2d, 0xeb, 0x33, 0xa0, 0xf4,
    0xa1, 0x39, 0x45, 0xd8, 0x98, 0xc2, 0x96, 0x4f, 0xe3, 0x42, 0xe2, 0xfe, 0x1a,
    0x7f, 0x9b, 0x8e, 0xe7, 0xeb, 0x4a, 0x7c, 0x0f, 0x9e, 0x16, 0x2b, 0xce, 0x33,
    0x57, 0x6b, 0x31, 0x5e, 0xce, 0xcb, 0xb6, 0x40, 0x68, 0x37, 0xbf, 0x51, 0xf5};

// A DER Ecdsa-Sig-Value of the largest size, for tests that do not verify.
std::vector<std::byte> fake_signature() {
  std::vector<std::byte> s{std::byte{0x30}, std::byte{70}, std::byte{0x02}, std::byte{33},
                           std::byte{0}};
  s.resize(s.size() + 32, std::byte{0x91});
  s.insert(s.end(), {std::byte{0x02}, std::byte{33}, std::byte{0}});
  s.resize(s.size() + 32, std::byte{0x92});
  return s;
}

leaf_profile profile() {
  return {.serial = serial,
          .common_name = "vtr.local",
          .dns_name = "vtr.local",
          .ip_addresses = addresses,
          .subject_key_id = key_id};
}

std::array<std::byte, p256_spki_size> spki_buf;
std::span<const std::byte> spki() {
  return p256_spki(std::span<const std::byte, 65>(std::as_bytes(std::span(generator))), spki_buf);
}

using names_type = std::span<const std::string_view>;

// With `more` through issue_for_names.
std::span<const std::byte> issue_into(std::span<std::byte> out, const leaf_profile& p,
                                      std::optional<names_type> more) {
  const auto sig = fake_signature();
  const auto sign = [&](bytes) { return std::span<const std::byte>(sig); };
  return more ? issue_for_names(p, *more, spki(), sign, out) : issue(p, spki(), sign, out);
}

std::vector<std::byte> issued(const leaf_profile& p, std::size_t room = 1024,
                              std::optional<names_type> more = {}) {
  std::vector<std::byte> out(room);
  const auto cert = issue_into(out, p, more);
  return {cert.begin(), cert.end()};
}

enum class thrown { none, out_of_space, invalid_argument, other };
using issue_fn = std::span<const std::byte> (*)(std::span<std::byte>, const leaf_profile&,
                                                std::optional<names_type>);
thrown throws_of(const leaf_profile& p, std::size_t room, std::optional<names_type> more = {}) {
  std::vector<std::byte> out(room);
  volatile issue_fn call = &issue_into;
  try {
    (void)call(out, p, more);
  } catch (const vtr::out_of_space& e) {
    return e.code() == vtr::errc::no_space ? thrown::out_of_space : thrown::other;
  } catch (const vtr::invalid_argument& e) {
    return e.code() == vtr::errc::invalid_argument ? thrown::invalid_argument : thrown::other;
  } catch (...) {
    return thrown::other;
  }
  return thrown::none;
}

std::vector<std::pair<name_type, std::vector<std::byte>>> names_of(const certificate& c) {
  std::vector<std::pair<name_type, std::vector<std::byte>>> out;
  for_each_name(c.san, [&](const general_name& n) {
    out.emplace_back(n.type, std::vector<std::byte>(n.value.begin(), n.value.end()));
    return true;
  });
  return out;
}

// The Name CN=<cn>, as issue() writes it.
std::vector<std::byte> cn_name(std::string_view cn) {
  const auto n = static_cast<std::uint8_t>(cn.size());
  std::vector<std::byte> out{std::byte{0x30}, std::byte(n + 11), std::byte{0x31}, std::byte(n + 9),
                             std::byte{0x30}, std::byte(n + 7),  std::byte{0x06}, std::byte{3},
                             std::byte{0x55}, std::byte{0x04},   std::byte{0x03}, std::byte{0x0c},
                             std::byte(n)};
  for (char ch : cn)
    out.push_back(static_cast<std::byte>(ch));
  return out;
}

} // namespace

TEST_CASE("issue: the leaf parses with every field of the profile") {
  const auto der = issued(profile());
  auto cert = parse(der);
  REQUIRE(cert.has_value());
  CHECK_EQ(cert->version, 3);
  CHECK_EQ(cert->der.size(), der.size());
  CHECK(cert->sig_alg == signature_algorithm::ecdsa_sha256);
  auto expected_serial = std::vector<std::byte>(serial.begin(), serial.end());
  expected_serial[0] &= std::byte{0x7f};
  CHECK(der::equal(cert->serial, expected_serial));
  CHECK(der::equal(cert->issuer, cn_name("vtr.local")));
  CHECK(der::equal(cert->subject, cn_name("vtr.local")));
  CHECK(cert->self_issued());
  CHECK_EQ(cert->not_before, der::days_from_civil(2026, 1, 1) * 86400);
  CHECK_EQ(cert->not_after, der::days_from_civil(9999, 12, 31) * 86400 + 86399);
  CHECK(cert->key.algorithm == key_algorithm::ec_p256);
  CHECK(der::equal(cert->key.spki, spki()));
  CHECK(cert->has_basic_constraints);
  CHECK(cert->basic_constraints_critical);
  CHECK(!cert->is_ca);
  CHECK(cert->has_key_usage);
  CHECK_EQ(cert->key_usage, key_usage::digital_signature);
  // keyUsage is critical: parse keeps no flag for it, so its encoding is looked for.
  const std::array<std::byte, 8> critical_ku = {std::byte{0x06}, std::byte{0x03}, std::byte{0x55},
                                                std::byte{0x1d}, std::byte{0x0f}, std::byte{0x01},
                                                std::byte{0x01}, std::byte{0xff}};
  CHECK(std::search(der.begin(), der.end(), critical_ku.begin(), critical_ku.end()) != der.end());
  CHECK(cert->has_eku);
  CHECK_EQ(cert->eku, eku::server_auth);
  CHECK(cert->has_subject_key_id);
  CHECK(der::equal(cert->subject_key_id, key_id));
  CHECK(!cert->has_authority_key_id);
  CHECK(cert->has_san);
  CHECK(!cert->san_critical);
  const auto names = names_of(*cert);
  REQUIRE(names.size() == 3u);
  CHECK(names[0].first == name_type::dns_name);
  CHECK_EQ(der::as_chars(names[0].second), "vtr.local");
  CHECK(names[1].first == name_type::ip_address);
  CHECK(der::equal(names[1].second, v4));
  CHECK(names[2].first == name_type::ip_address);
  CHECK(der::equal(names[2].second, v6));
  CHECK(der::equal(cert->signature, fake_signature()));
}

TEST_CASE("issue: further names stand after the first, each a host name") {
  leaf_profile p = profile();
  const std::string_view more[] = {"attic.example", "10-1.example"};
  const auto der = issued(p, 1024, more);
  CHECK(der::equal(issued(p, 1024, names_type()), issued(p))); // none: as issue() has it
  auto cert = parse(der);
  REQUIRE(cert.has_value());
  const auto names = names_of(*cert);
  REQUIRE(names.size() == 5u);
  CHECK_EQ(der::as_chars(names[0].second), "vtr.local");
  CHECK_EQ(der::as_chars(names[1].second), "attic.example");
  CHECK_EQ(der::as_chars(names[2].second), "10-1.example");
  CHECK(names[2].first == name_type::dns_name);
  CHECK(der::equal(names[3].second, v4));
  CHECK(match_host(*cert, *reference_identity::from_host("attic.example")).has_value());
  // As many octets as the comment of issue_for_names says.
  CHECK(der.size() <= leaf_bound(p.dns_name.size(), 2, p.common_name.size()) + 4 + 13 + 4 + 12);
  // Alone they make a subjectAltName too.
  p.dns_name = {};
  p.ip_addresses = {};
  const auto alone_der = issued(p, 1024, more);
  auto alone = parse(alone_der);
  REQUIRE(alone.has_value());
  CHECK_EQ(names_of(*alone).size(), 2u);
  for (const std::string_view bad : {"", "*.example", "10.0.0.7", "a b"}) {
    const std::string_view with_bad[] = {"attic.example", bad};
    CHECK_EQ(throws_of(p, 1024, with_bad), thrown::invalid_argument);
  }
}

TEST_CASE("issue: the leaf matches its name and each address, and no other") {
  const auto der = issued(profile());
  auto cert = parse(der);
  REQUIRE(cert.has_value());
  CHECK(match_host(*cert, *reference_identity::from_host("vtr.local")).has_value());
  CHECK(match_host(*cert, *reference_identity::from_ip(v4)).has_value());
  CHECK(match_host(*cert, *reference_identity::from_ip(v6)).has_value());
  CHECK(!match_host(*cert, *reference_identity::from_host("other.local")).has_value());
  const std::array<std::byte, 4> other = {std::byte{192}, std::byte{0}, std::byte{2}, std::byte{8}};
  CHECK(!match_host(*cert, *reference_identity::from_ip(other)).has_value());
}

TEST_CASE("issue: signed by a P-256 key, the signature verifies under the leaf's own key") {
  namespace crypto = vtr::crypto;
  vtr::random::seeded_source src(11);
  auto drbg = crypto::hmac_drbg::instantiate({.entropy = vtr::random::entropy_ref(src)});
  REQUIRE(drbg.has_value());
  auto key = crypto::ecdsa_p256_sha256::signer::generate(*drbg);
  REQUIRE(key.has_value());
  std::array<std::byte, p256_spki_size> key_spki;
  const auto pk = p256_spki(key->public_key(), key_spki);
  // RFC 7093 method 1: the leftmost 160 bits of the SHA-256 of the point.
  const auto digest = crypto::sha256::hash(key->public_key());
  std::array<std::byte, 20> ski{};
  std::copy_n(digest.begin(), 20, ski.begin());
  leaf_profile p = profile();
  p.subject_key_id = ski;
  std::vector<std::byte> out(leaf_bound(p.dns_name.size(), 2, p.common_name.size()));
  int signs = 0;
  const auto der = issue(
      p, pk,
      [&](bytes tbs) {
        ++signs;
        auto s = key->sign(*drbg, tbs);
        if (!s)
          throw vtr::invalid_argument(vtr::errc::unsupported);
        return *s;
      },
      out);
  CHECK_EQ(signs, 1);
  auto cert = parse(der);
  REQUIRE(cert.has_value());
  CHECK(der::equal(cert->subject_key_id, ski));
  CHECK(der::equal(cert->key.key, key->public_key()));
  checked_verifier v;
  CHECK(v.verify(cert->sig_alg, cert->key, cert->tbs, cert->signature));
  CHECK_EQ(v.disagreements, 0u);
  // The signature covers the TBS: a changed byte of it does not verify.
  std::vector<std::byte> changed(cert->tbs.begin(), cert->tbs.end());
  changed[changed.size() - 1] ^= std::byte{1};
  CHECK(!v.verify(cert->sig_alg, cert->key, changed, cert->signature));
}

TEST_CASE("issue: without a name or an address there is no subjectAltName") {
  leaf_profile p = profile();
  p.dns_name = {};
  p.ip_addresses = {};
  const auto der = issued(p);
  auto cert = parse(der);
  REQUIRE(cert.has_value());
  CHECK(!cert->has_san);
  CHECK(cert->has_subject_key_id);
  p.dns_name = "vtr.local";
  const auto named_der = issued(p);
  auto named = parse(named_der);
  REQUIRE(named.has_value());
  CHECK_EQ(names_of(*named).size(), 1u);
  p.dns_name = {};
  p.ip_addresses = std::span(addresses).first(1);
  const auto addressed_der = issued(p);
  auto addressed = parse(addressed_der);
  REQUIRE(addressed.has_value());
  CHECK_EQ(names_of(*addressed).size(), 1u);
}

TEST_CASE("issue: the serial's top bit is cleared, and a serial zero below it is refused") {
  leaf_profile p = profile();
  const auto all_ones = filled<16>(0xff, 0);
  p.serial = all_ones;
  const auto der = issued(p);
  auto cert = parse(der);
  REQUIRE(cert.has_value());
  CHECK_EQ(cert->serial.size(), 16u);
  CHECK_EQ(static_cast<int>(cert->serial[0]), 0x7f);
  std::array<std::byte, 16> top_only{};
  top_only[0] = std::byte{0x80};
  p.serial = top_only;
  CHECK_EQ(throws_of(p, 1024), thrown::invalid_argument);
  std::array<std::byte, 16> last_only{};
  last_only[15] = std::byte{1};
  p.serial = last_only;
  const auto small_der = issued(p);
  auto small = parse(small_der);
  REQUIRE(small.has_value());
  CHECK_EQ(small->serial.size(), 1u);
}

TEST_CASE("issue: a profile it cannot write is invalid_argument") {
  leaf_profile p = profile();
  CHECK_EQ(throws_of(p, 1024), thrown::none);
  p.common_name = "";
  CHECK_EQ(throws_of(p, 1024), thrown::invalid_argument);
  const std::string longest(64, 'a');
  p.common_name = longest;
  CHECK_EQ(throws_of(p, 1024), thrown::none);
  const std::string too_long(65, 'a');
  p.common_name = too_long;
  CHECK_EQ(throws_of(p, 1024), thrown::invalid_argument);
  p.common_name = "tab\there";
  CHECK_EQ(throws_of(p, 1024), thrown::invalid_argument);
  p.common_name = "del\x7f";
  CHECK_EQ(throws_of(p, 1024), thrown::invalid_argument);
  p.common_name = "~ printable";
  CHECK_EQ(throws_of(p, 1024), thrown::none);
  p = profile();
  p.dns_name = "*.local";
  CHECK_EQ(throws_of(p, 1024), thrown::invalid_argument);
  p.dns_name = "bad_label.local";
  CHECK_EQ(throws_of(p, 1024), thrown::invalid_argument);
  p.dns_name = "trailing.";
  CHECK_EQ(throws_of(p, 1024), thrown::invalid_argument);
  p = profile();
  const std::array<std::byte, 5> five{};
  const std::span<const std::byte> odd[] = {v4, five};
  p.ip_addresses = odd;
  CHECK_EQ(throws_of(p, 1024), thrown::invalid_argument);
}

template <class Sig>
thrown throws_when_signed_with(const Sig& answer) {
  static const Sig* given;
  given = &answer;
  std::vector<std::byte> out(1024);
  using signed_fn = void (*)(const leaf_profile&, std::span<std::byte>);
  volatile signed_fn call = [](const leaf_profile& q, std::span<std::byte> o) {
    (void)issue(q, spki(), [](bytes) { return *given; }, o);
  };
  try {
    call(profile(), out);
  } catch (const vtr::invalid_argument& e) {
    return e.code() == vtr::errc::invalid_argument ? thrown::invalid_argument : thrown::other;
  } catch (...) {
    return thrown::other;
  }
  return thrown::none;
}

TEST_CASE("issue: a signer that says no is invalid_argument, and its yes is written") {
  using signature = std::vector<std::byte>;
  using perhaps = std::optional<signature>;
  using or_why = std::expected<signature, int>;
  CHECK_EQ(throws_when_signed_with(perhaps()), thrown::invalid_argument);
  CHECK_EQ(throws_when_signed_with(or_why(std::unexpect, 7)), thrown::invalid_argument);
  CHECK_EQ(throws_when_signed_with(signature()), thrown::invalid_argument);
  CHECK_EQ(throws_when_signed_with(perhaps(signature())), thrown::invalid_argument);
  CHECK_EQ(throws_when_signed_with(perhaps(fake_signature())), thrown::none);
  CHECK_EQ(throws_when_signed_with(or_why(fake_signature())), thrown::none);

  std::vector<std::byte> out(1024);
  const auto der = issue(profile(), spki(), [](bytes) { return perhaps(fake_signature()); }, out);
  const auto cert = parse(der);
  REQUIRE(cert.has_value());
  CHECK(std::ranges::equal(cert->signature, fake_signature()));
}

TEST_CASE("issue: every buffer shorter than the certificate is out_of_space") {
  const auto der = issued(profile());
  for (std::size_t room = 0; room < der.size(); ++room)
    CHECK_EQ(throws_of(profile(), room), thrown::out_of_space);
  CHECK_EQ(throws_of(profile(), der.size()), thrown::none);
}

TEST_CASE("issue: leaf_bound covers the largest profile of each shape") {
  const std::string longest_cn(64, 'c');
  std::string longest_dns;
  for (int i = 0; i < 4; ++i)
    longest_dns += std::string(61, 'd') + ".";
  longest_dns += "local"; // 253 octets
  REQUIRE(longest_dns.size() == 253u);
  std::vector<std::span<const std::byte>> many;
  for (int i = 0; i < 8; ++i)
    many.emplace_back(v6);
  const std::size_t sizes[] = {0, 1, 2, 8};
  for (const std::size_t ips : sizes)
    for (const bool dns : {false, true}) {
      leaf_profile p = profile();
      p.common_name = longest_cn;
      p.dns_name = dns ? std::string_view(longest_dns) : std::string_view{};
      p.ip_addresses = std::span(many).first(ips);
      const auto der = issued(p, 4096);
      const std::size_t bound = leaf_bound(p.dns_name.size(), ips, p.common_name.size());
      CHECK(der.size() <= bound);
      CHECK(bound - der.size() <= 8); // tight: only the lengths' worst cases
    }
  static_assert(leaf_bound(9, 2, 9) < 1024); // a host's buffer for vtr.local and two addresses
}
