// read_p256_key on what lies beside a server's certificate: the two forms that programs write,
// text and other blocks around them, every other thing that a person may give in its place, and
// what the reading leaves in memory. No key of the tests is anybody's: they are counted bytes.
#include "support.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/testing/own_stack.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/x509/der_writer.hpp>
#include <vtr/x509/detail/oids.hpp>
#include <vtr/x509/private_key.hpp>

using namespace vtr;
using namespace vtr::x509;
using x509::testing::der_of;
using x509::testing::pem_block;
using why = key_refusal;
using scalar = std::array<std::byte, 32>;
namespace oid = x509::detail::oid;

namespace {

constexpr std::string_view pkcs8_label = "PRIVATE KEY", sec1_label = "EC PRIVATE KEY";

constexpr scalar counted = [] {
  scalar out;
  for (std::size_t i = 0; i < out.size(); ++i)
    out[i] = static_cast<std::byte>(0x81 + i);
  return out;
}();

// How a key's bytes are made; as openssl writes them unless something is said.
struct shape {
  bytes curve = oid::p256;
  bytes algorithm = oid::ec_public_key;
  std::uint64_t version = 1; // of the inner form
  std::size_t scalar_size = 32;
  bool curve_inside = false;
  bool public_key = true;
  bool more_inside = false; // an element that no form has
  bool more_outside = false;
};

std::vector<std::byte> written(const der::writer& w) {
  return {w.written().begin(), w.written().end()};
}

// RFC 5915's ECPrivateKey.
std::vector<std::byte> sec1(const shape& s) {
  std::array<std::byte, 700> room;
  der::writer w(room);
  const auto all = w.open(der::tag::sequence);
  w.integer(s.version);
  std::vector<std::byte> key(counted.begin(), counted.end());
  key.resize(s.scalar_size);
  w.octets(key);
  if (s.curve_inside) {
    const auto named = w.open(der::tag::context_constructed(0));
    w.oid(s.curve);
    w.close(named);
  }
  if (s.public_key) {
    const auto point = w.open(der::tag::context_constructed(1));
    w.bits(std::vector(65, std::byte{4}));
    w.close(point);
  }
  if (s.more_inside)
    w.null();
  w.close(all);
  return written(w);
}

// RFC 5958's OneAsymmetricKey around it.
std::vector<std::byte> pkcs8(const shape& s, std::optional<bytes> inner = {}) {
  std::array<std::byte, 900> room;
  der::writer w(room);
  const auto all = w.open(der::tag::sequence);
  w.integer(0);
  const auto algorithm = w.open(der::tag::sequence);
  w.oid(s.algorithm);
  w.oid(s.curve);
  w.close(algorithm);
  const auto key = sec1(s);
  w.octets(inner ? *inner : bytes(key));
  if (s.more_outside)
    w.null();
  w.close(all);
  return written(w);
}

std::string usual() { return pem_block(pkcs8_label, pkcs8({})); }
std::string older(shape s = {}) {
  s.curve_inside = true;
  return pem_block(sec1_label, sec1(s));
}

// Whether `text` gives the counted key. From a copy of exactly its size.
bool gives(std::string_view text) {
  const std::unique_ptr<char[]> exact(new char[text.size()]);
  std::ranges::copy(text, exact.get());
  scalar out{};
  const auto read = read_p256_key({exact.get(), text.size()}, out);
  if (!read)
    std::printf("refused for %d in line %zu\n", static_cast<int>(read.error().why),
                read.error().line);
  return read.has_value() && out == counted;
}

// Whether it is refused so, and nothing is written.
bool refused(std::string_view text, why reason, std::size_t line) {
  const std::unique_ptr<char[]> exact(new char[text.size()]);
  std::ranges::copy(text, exact.get());
  scalar out{};
  const auto read = read_p256_key({exact.get(), text.size()}, out);
  if (read) {
    std::printf("it was read\n");
    return false;
  }
  if (read.error() != key_error{reason, line})
    std::printf("refused for %d in line %zu\n", static_cast<int>(read.error().why),
                read.error().line);
  return read.error() == key_error{reason, line} && out == scalar{};
}

// `text` with the one `from` in it made `to`.
std::string replaced(std::string text, std::string_view from, std::string_view to) {
  const auto at = text.find(from);
  REQUIRE(at != std::string::npos);
  return text.replace(at, from.size(), to);
}

} // namespace

TEST_CASE("a P-256 key is read in both forms that programs write") {
  CHECK(gives(usual()));
  CHECK(gives(older()));
  CHECK(gives(pem_block(pkcs8_label, pkcs8({.curve_inside = true}))));
  CHECK(gives(pem_block(pkcs8_label, pkcs8({.public_key = false}))));
  CHECK(gives(older({.public_key = false})));
}

TEST_CASE("line ends, blanks and what stands before a key do no harm") {
  const auto der = pkcs8({});
  CHECK(gives(pem_block(pkcs8_label, der, "\r\n")));
  CHECK(gives(pem_block(pkcs8_label, der, "\r")));
  CHECK(gives(pem_block(pkcs8_label, der, " \t\n", "  ")));
  CHECK(gives("\xef\xbb\xbf" + usual()));
  CHECK(gives(usual().substr(0, usual().size() - 1)));
  // openssl ecparam -genkey writes the curve first; a file may have the certificates too.
  CHECK(gives("-----BEGIN EC PARAMETERS-----\nBggq\n-----END EC PARAMETERS-----\n" + older()));
  CHECK(gives("My PRIVATE KEY\n" + pem_block("CERTIFICATE", der_of("leaf")) + usual()));
  // The first of two counts.
  CHECK(gives(usual() + pem_block(pkcs8_label, pkcs8({.version = 7}))));
}

TEST_CASE("a file without a private key says what it is, with the line") {
  CHECK(refused("", why::no_key, 1));
  CHECK(refused("the PRIVATE KEY is in the safe\n", why::no_key, 1));
  CHECK(refused("\n" + pem_block("CERTIFICATE", der_of("leaf")), why::certificate, 2));
  CHECK(refused("\n\n" + pem_block("PUBLIC KEY", der_of("leaf")), why::public_key, 3));
  CHECK(refused(pem_block("CERTIFICATE", der_of("leaf")) + pem_block("PUBLIC KEY", {}),
                why::certificate, 1));
  for (const char* label : {"CERTIFICATE REQUEST", "NEW CERTIFICATE REQUEST"})
    CHECK(refused(pem_block(label, der_of("leaf")), why::request, 1));
  CHECK(refused("\xff\xfe-\0-", why::utf16, 1));
  CHECK(refused(der::as_chars(pkcs8({})), why::binary, 1));
  CHECK(refused(der::as_chars(sec1({.curve_inside = true})), why::binary, 1)); // 119 bytes
}

TEST_CASE("a key that is locked with a password is told, in both forms") {
  CHECK(refused("a\n" + pem_block("ENCRYPTED PRIVATE KEY", pkcs8({})), why::locked, 2));
  CHECK(refused(replaced(older(), "KEY-----\n",
                         "KEY-----\nProc-Type: 4,ENCRYPTED\nDEK-Info: AES-256-CBC,00\n\n"),
                why::locked, 1));
}

TEST_CASE("a key of another kind is told, and one of RSA by its name") {
  CHECK(refused(pem_block("RSA PRIVATE KEY", pkcs8({})), why::rsa, 1));
  // One of 2048 bits is longer than what this keeps; a short one is not.
  const std::vector<std::byte> inner(200, std::byte{1});
  const shape rsa{.algorithm = oid::rsa_encryption};
  CHECK(refused(pem_block(pkcs8_label, pkcs8(rsa, inner)), why::rsa, 1));
  const std::vector<std::byte> long_one(600, std::byte{1});
  CHECK(refused("\n" + pem_block(pkcs8_label, pkcs8(rsa, long_one)), why::rsa, 2));
  CHECK(refused(pem_block(pkcs8_label, pkcs8({}, long_one)), why::other_kind, 1));

  CHECK(refused(pem_block(pkcs8_label, pkcs8({.algorithm = oid::ed25519})), why::other_kind, 1));
  CHECK(refused(pem_block(pkcs8_label, pkcs8({.curve = oid::p384})), why::other_kind, 1));
  CHECK(refused(older({.curve = oid::p384}), why::other_kind, 1));
  CHECK(refused(pem_block(sec1_label, sec1({})), why::other_kind, 1)); // which curve, nobody says
  for (const char* label : {"DSA PRIVATE KEY", "OPENSSH PRIVATE KEY"})
    CHECK(refused(pem_block(label, pkcs8({})), why::other_kind, 1));
}

TEST_CASE("half a key is told, at the line where it begins") {
  const std::string text = usual();
  CHECK(refused("one\n" + text.substr(0, 100), why::cut_off, 2));
  CHECK(refused("one\n" + text.substr(0, 100) + "\n" + text, why::cut_off, 2));
  CHECK(refused("one\n" + text.substr(60), why::cut_off, 5));
}

TEST_CASE("a damaged key is told, at the line that is wrong") {
  const std::string text = usual();
  CHECK(refused(replaced(text, "\nM", "\n*"), why::damaged, 2));
  CHECK(
      refused(replaced(text, "BEGIN PRIVATE KEY-----", "BEGIN PRIVATE KEY----"), why::damaged, 1));
  CHECK(refused(replaced(text, "END PRIVATE KEY", "END EC PRIVATE KEY"), why::damaged, 5));
  CHECK(refused(replaced(text, "END PRIVATE KEY-----", "END PRIVATE KEY----"), why::damaged, 5));
  CHECK(refused(replaced(text, "\n-----END", "A\n-----END"), why::damaged, 1)); // no whole byte
  CHECK(refused(pem_block(pkcs8_label, {}), why::damaged, 1));
}

TEST_CASE("a key whose lines have become one is damaged, and of no other kind") {
  // As a variable of a shell or of a container's settings may have it.
  for (const char* between : {"", " ", "\\n"})
    for (const std::string& text : {usual(), older()}) {
      std::string one;
      for (const char c : text)
        one += c == '\n' ? between : std::string(1, c);
      CHECK(refused(one, why::damaged, 1));
      CHECK(refused("\n" + one + "\n", why::damaged, 2));
    }
}

TEST_CASE("bytes that are no such key are damage, whichever part is wrong") {
  for (const shape& s : {shape{.version = 2}, shape{.scalar_size = 31}, shape{.scalar_size = 33},
                         shape{.more_inside = true}}) {
    CHECK(refused(pem_block(pkcs8_label, pkcs8(s)), why::damaged, 1));
    CHECK(refused(older(s), why::damaged, 1));
  }
  CHECK(refused(pem_block(pkcs8_label, pkcs8({.more_outside = true})), why::damaged, 1));
  auto longer = pkcs8({});
  longer.push_back(std::byte{0});
  CHECK(refused(pem_block(pkcs8_label, longer), why::damaged, 1));
  // Every key that ends too early.
  for (const bool outer : {true, false}) {
    const auto whole = outer ? pkcs8({}) : sec1({.curve_inside = true});
    for (std::size_t n = 0; n < whole.size(); ++n)
      CHECK(refused(pem_block(outer ? pkcs8_label : sec1_label, bytes(whole).first(n)),
                    why::damaged, 1));
  }
}

TEST_CASE("each refusal of a key has a sentence of its own") {
  std::vector<std::string_view> seen;
  for (int i = 0; describe(key_error{static_cast<why>(i)}) != "unknown"; ++i) {
    const auto text = describe(key_error{static_cast<why>(i)});
    CHECK(text.size() > 20);
    CHECK(!std::ranges::contains(seen, text));
    seen.push_back(text);
  }
  CHECK(seen.size() > static_cast<std::size_t>(why::damaged));
}

#if defined(VTR_TESTING_OWN_STACK)
TEST_CASE("nothing of a key that was read or refused stays on the stack") {
  const std::string good = usual(), old = older();
  const std::string bad = pem_block(pkcs8_label, pkcs8({.more_outside = true}));
  for (const std::string* text : {&good, &old, &bad}) {
    vtr::testing::own_stack stack;
    scalar out{};
    bool read = false;
    auto work = [&] { read = read_p256_key(*text, out).has_value(); };
    stack.run(work);
    CHECK_EQ(read, text != &bad);
    CHECK(!stack.holds(std::span(counted).first(8)));
    CHECK(!stack.holds(std::span(counted).last(8)));
  }
}
#endif
