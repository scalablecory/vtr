// Server identity checks (RFC 9525): presented DNS names and wildcards, IP literals, and
// matching against the leaf's subjectAltName only.
#include "support.hpp"
#include <array>
#include <string>
#include <vtr/testing/testing.hpp>
#include <vtr/x509/hostname.hpp>

using namespace vtr::x509;
using namespace vtr::x509::testing;

namespace {

reference_identity host(std::string_view h) {
  auto id = reference_identity::from_host(h);
  REQUIRE(id.has_value());
  return *id;
}

bool matches(const std::string& cert_name, std::string_view h) {
  auto c = parse(der_of(cert_name));
  REQUIRE(c.has_value());
  return match_host(*c, host(h)).has_value();
}

std::size_t ip_len(std::string_view text, std::array<std::byte, 16>& out) {
  return parse_ip(text, out);
}

} // namespace

TEST_CASE("hostname: presented DNS name syntax") {
  CHECK(valid_dns_name("example.com", false));
  CHECK(valid_dns_name("a-b.example.com", false));
  CHECK(valid_dns_name("1.example.com", false));
  CHECK(valid_dns_name("xn--bcher-kva.example", false));
  CHECK(valid_dns_name("localhost", false));
  CHECK(!valid_dns_name("", false));
  CHECK(!valid_dns_name("example.com.", false));
  CHECK(!valid_dns_name(".example.com", false));
  CHECK(!valid_dns_name("a..example.com", false));
  CHECK(!valid_dns_name("-a.example.com", false));
  CHECK(!valid_dns_name("a-.example.com", false));
  CHECK(!valid_dns_name("a_b.example.com", false));
  CHECK(!valid_dns_name("a b.example.com", false));
  CHECK(!valid_dns_name("192.0.2.1", false));
  CHECK(!valid_dns_name("example.123", false));
  CHECK(valid_dns_name(std::string(63, 'a') + ".com", false));
  CHECK(!valid_dns_name(std::string(64, 'a') + ".com", false));
  std::string long_name;
  while (long_name.size() < 250)
    long_name += "abcdefghi.";
  long_name += "com"; // 253 octets
  CHECK(valid_dns_name(long_name, false));
  CHECK(!valid_dns_name("a" + long_name, false));
}

TEST_CASE("hostname: wildcards only as the whole leftmost label") {
  CHECK(valid_dns_name("*.example.com", true));
  CHECK(!valid_dns_name("*.example.com", false));
  CHECK(!valid_dns_name("f*.example.com", true));
  CHECK(!valid_dns_name("*f.example.com", true));
  CHECK(!valid_dns_name("a.*.example.com", true));
  CHECK(!valid_dns_name("**.example.com", true));
  CHECK(!valid_dns_name("*.*.example.com", true));
}

TEST_CASE("hostname: name-constraint DNS syntax") {
  CHECK(valid_dns_constraint(""));
  CHECK(valid_dns_constraint("example.com"));
  CHECK(!valid_dns_constraint(".example.com"));
  CHECK(!valid_dns_constraint("*.example.com"));
}

TEST_CASE("hostname: exact names match without case") {
  CHECK(match_dns("example.com", "example.com"));
  CHECK(match_dns("Example.COM", "eXample.com"));
  CHECK(!match_dns("example.com", "www.example.com"));
  CHECK(!match_dns("www.example.com", "example.com"));
  CHECK(!match_dns("example.com", "example.co"));
  CHECK(!match_dns("example.com", ""));
  CHECK(match_dns("xn--bcher-kva.example", "XN--BCHER-KVA.example"));
}

TEST_CASE("hostname: a wildcard matches exactly one label") {
  CHECK(match_dns("*.example.com", "www.example.com"));
  CHECK(match_dns("*.example.com", "WWW.EXAMPLE.COM"));
  CHECK(!match_dns("*.example.com", "example.com"));
  CHECK(!match_dns("*.example.com", "a.b.example.com"));
  CHECK(!match_dns("*.example.com", ".example.com"));
  CHECK(!match_dns("*.example.com", "www.example.org"));
  CHECK(match_dns("*.example.com", "xn--bcher-kva.example.com"));
}

TEST_CASE("hostname: a wildcard over fewer than two labels matches nothing") {
  CHECK(!match_dns("*.com", "example.com"));
  CHECK(!match_dns("*", "example"));
  CHECK(!match_dns("*", "com"));
  CHECK(match_dns("*.co.uk", "example.co.uk")); // no public suffix list (README)
}

TEST_CASE("hostname: IPv4 literals") {
  std::array<std::byte, 16> a{};
  REQUIRE(ip_len("192.0.2.1", a) == 4);
  CHECK(a[0] == std::byte{192} && a[3] == std::byte{1});
  CHECK_EQ(ip_len("0.0.0.0", a), 4u);
  CHECK_EQ(ip_len("255.255.255.255", a), 4u);
  CHECK_EQ(ip_len("256.0.0.1", a), 0u);
  CHECK_EQ(ip_len("1.2.3", a), 0u);
  CHECK_EQ(ip_len("1.2.3.4.5", a), 0u);
  CHECK_EQ(ip_len("01.2.3.4", a), 0u);
  CHECK_EQ(ip_len("1.2.3.4.", a), 0u);
  CHECK_EQ(ip_len("1..3.4", a), 0u);
  CHECK_EQ(ip_len("0x1.2.3.4", a), 0u);
  CHECK_EQ(ip_len("1111.2.3.4", a), 0u);
}

TEST_CASE("hostname: IPv6 literals") {
  std::array<std::byte, 16> a{};
  REQUIRE(ip_len("2001:db8::1", a) == 16);
  CHECK(a[0] == std::byte{0x20} && a[1] == std::byte{0x01} && a[3] == std::byte{0xb8});
  CHECK(a[15] == std::byte{1} && a[14] == std::byte{0});
  CHECK_EQ(ip_len("::", a), 16u);
  CHECK_EQ(ip_len("::1", a), 16u);
  CHECK(a[15] == std::byte{1});
  CHECK_EQ(ip_len("1::", a), 16u);
  CHECK(a[1] == std::byte{1} && a[15] == std::byte{0});
  CHECK_EQ(ip_len("1:2:3:4:5:6:7:8", a), 16u);
  CHECK(a[14] == std::byte{0} && a[15] == std::byte{8});
  CHECK_EQ(ip_len("::ffff:192.0.2.1", a), 16u);
  CHECK(a[10] == std::byte{0xff} && a[12] == std::byte{192} && a[15] == std::byte{1});
  CHECK_EQ(ip_len("2001:DB8::A", a), 16u);
  CHECK_EQ(ip_len("1:2:3:4:5:6:7:8:9", a), 0u);
  CHECK_EQ(ip_len("1:2:3:4:5:6:7", a), 0u);
  CHECK_EQ(ip_len("1::2::3", a), 0u);
  CHECK_EQ(ip_len(":1:2:3:4:5:6:7", a), 0u);
  CHECK_EQ(ip_len("1:2:3:4:5:6:7:", a), 0u);
  CHECK_EQ(ip_len("12345::1", a), 0u);
  CHECK_EQ(ip_len("g::1", a), 0u);
  CHECK_EQ(ip_len("1:2:3:4:5:6:7::8", a), 0u);
  CHECK_EQ(ip_len("1:2:3:4:5:6:7:1.2.3.4", a), 0u);
  CHECK_EQ(ip_len("fe80::1%eth0", a), 0u);
}

TEST_CASE("hostname: reference identities") {
  CHECK(host("example.com").type() == reference_identity::kind::dns);
  CHECK_EQ(host("example.com.").dns(), "example.com");
  CHECK(host("192.0.2.1").type() == reference_identity::kind::ip);
  CHECK_EQ(host("192.0.2.1").ip().size(), 4u);
  CHECK_EQ(host("2001:db8::1").ip().size(), 16u);
  CHECK(!reference_identity::from_host("*.example.com").has_value());
  CHECK(!reference_identity::from_host("").has_value());
  CHECK(!reference_identity::from_host("a_b.example.com").has_value());
  CHECK(!reference_identity::from_host("01.2.3.4").has_value());
  CHECK(!reference_identity::from_host("2001:db8::g").has_value());
  const std::byte four[4] = {};
  CHECK(reference_identity::from_ip(four).has_value());
  CHECK(!reference_identity::from_ip(std::span(four).first(3)).has_value());
  CHECK(reference_identity::none().type() == reference_identity::kind::none);
}

// Review P10C-10: the identity copies the name; the caller's buffer may change or die.
TEST_CASE("hostname: a reference identity outlives the caller's string") {
  std::string buf = "example.com";
  auto id = reference_identity::from_host(buf);
  REQUIRE(id.has_value());
  buf.assign("xxxxxxx.yyy");
  CHECK_EQ(id->dns(), "example.com");
  auto c = parse(der_of("leaf"));
  REQUIRE(c.has_value());
  CHECK(match_host(*c, *id).has_value());
  // The longest name (253 octets) fits.
  std::string longest;
  for (int i = 0; i < 4; ++i)
    longest += std::string(i == 3 ? 61 : 63, 'a') + (i == 3 ? "" : ".");
  REQUIRE(longest.size() == 253u);
  auto big = reference_identity::from_host(std::string(longest));
  REQUIRE(big.has_value());
  CHECK_EQ(big->dns(), longest);
  CHECK(!reference_identity::from_host(longest + "a").has_value());
}

TEST_CASE("hostname: the leaf's DNS names") {
  CHECK(matches("leaf", "example.com"));
  CHECK(matches("leaf", "WWW.example.com"));
  CHECK(matches("leaf", "a.wild.example.com"));
  CHECK(!matches("leaf", "wild.example.com"));
  CHECK(!matches("leaf", "a.b.wild.example.com"));
  CHECK(!matches("leaf", "other.example.com"));
  CHECK(!matches("leaf", "example.org"));
}

TEST_CASE("hostname: the leaf's IP addresses, never as DNS names") {
  CHECK(matches("leaf", "192.0.2.1"));
  CHECK(matches("leaf", "2001:db8::1"));
  CHECK(matches("leaf", "2001:DB8:0:0:0:0:0:1"));
  CHECK(!matches("leaf", "192.0.2.2"));
  CHECK(!matches("leaf", "::ffff:192.0.2.1"));
}

TEST_CASE("hostname: no subjectAltName means no match, whatever the common name") {
  CHECK(!matches("leaf_no_san", "example.com"));
  CHECK(!matches("leaf_email_uri_only", "example.com"));
  auto c = parse(der_of("leaf_no_san"));
  REQUIRE(c.has_value());
  CHECK_EQ(to_string(match_host(*c, host("example.com")).error()), "host_mismatch");
  CHECK(match_host(*c, reference_identity::none()).has_value());
}

TEST_CASE("hostname: wildcards over a top-level domain match nothing") {
  CHECK(!matches("leaf_wildcards", "com"));
  CHECK(!matches("leaf_wildcards", "example.com"));
  CHECK(matches("leaf_wildcards", "www.example.org"));
}

// --- Behaviours from other implementations' suites (surveys/x509.md) --------------------

TEST_CASE("hostname: a U-label reference identity is refused; A-labels are the form (survey "
          "97)") {
  // "bücher.example" in UTF-8: the caller converts it to its A-label first.
  CHECK_EQ(to_string(reference_identity::from_host("b\xc3\xbc"
                                                   "cher.example")
                         .error()),
           "bad_reference_identity");
  CHECK(!reference_identity::from_host("\xe2\x98\x83.example").has_value());
  auto a = reference_identity::from_host("xn--bcher-kva.example");
  REQUIRE(a.has_value());
  CHECK_EQ(a->dns(), "xn--bcher-kva.example");
}

TEST_CASE("hostname: a NUL or control character is refused in either name (survey 98)") {
  using namespace std::string_view_literals;
  // The null-prefix attack: a presented or reference name that a C string would cut short.
  CHECK(!valid_dns_name("example.com\0.evil.example"sv, false));
  CHECK(!valid_dns_name("example.com\0"sv, true));
  CHECK(!valid_dns_name("exa\x07mple.com"sv, false));
  CHECK(!valid_dns_name("exa\x7fmple.com"sv, false));
  CHECK(!reference_identity::from_host("example.com\0.evil.example"sv).has_value());
  CHECK(!reference_identity::from_host("example.com\0"sv).has_value());
  CHECK(!reference_identity::from_host("exa\nmple.com"sv).has_value());
  // And the matcher never sees one: a certificate carrying it does not parse.
  CHECK(!parse(der_of("san_nul")).has_value());
}
