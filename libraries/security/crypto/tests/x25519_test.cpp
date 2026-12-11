// X25519 (RFC 7748) with both limb widths: the RFC's section 5.2 vectors and iterations
// (1 and 1,000; the 1,000,000-iteration value is in the README's "not run"), the 6.1
// Diffie-Hellman example, the Wycheproof set, and the key_exchange contract (agreement,
// the all-zero output refused, wrong peer sizes refused).
#include "vectors.hpp"
#include <cstring>
#include <vtr/crypto/detail/curve25519.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/crypto/x25519.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::crypto::testing;

namespace {

template <class L>
std::string x25519_hex(const std::string& k, const std::string& u) {
  const auto kb = hex(k), ub = hex(u);
  std::byte out[32];
  crypto::detail::curve25519<L>::x25519(out, kb.data(), ub.data());
  return to_hex(out);
}

template <class L>
void rfc7748_vectors() {
  CHECK_EQ(x25519_hex<L>("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4",
                         "e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c"),
           "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552");
  CHECK_EQ(x25519_hex<L>("4b66e9d4d1b4673c5ad22691957d6af5c11b6421e0ea01d42ca4169e7918ba0d",
                         "e5210f12786811d3f4b7959d0538ae2c31dbe7106fc03c3efc4cd549c715a493"),
           "95cbde9476e8907d7aade45cb4b873f88b595a68799fa152e6f8f7647aac7957");
}

// RFC 7748 5.2: k = u = 9; then k, u = X25519(k, u), k.
template <class L>
void iterate(int times, const char* expect_one, const char* expect_end) {
  std::byte k[32] = {std::byte{9}}, u[32] = {std::byte{9}}, out[32];
  for (int i = 1; i <= times; ++i) {
    crypto::detail::curve25519<L>::x25519(out, k, u);
    std::memcpy(u, k, 32);
    std::memcpy(k, out, 32);
    if (i == 1)
      CHECK_EQ(to_hex(k), expect_one);
  }
  CHECK_EQ(to_hex(k), expect_end);
}

template <class L>
int wycheproof() {
  int n = 0;
  for (const auto& c : read_vectors("wycheproof_x25519.rsp")) {
    // Every case, valid and acceptable (twists, non-canonical u, small order), has the
    // function's defined output.
    CHECK_EQ(x25519_hex<L>(c["private"], c["public"]), c["shared"]);
    ++n;
  }
  return n;
}

} // namespace

TEST_CASE("crypto x25519: RFC 7748 5.2 vectors, both limb widths") {
  rfc7748_vectors<std::uint32_t>();
#if defined(__SIZEOF_INT128__)
  rfc7748_vectors<std::uint64_t>();
#endif
}

TEST_CASE("crypto x25519: RFC 7748 5.2 iterated 1,000 times") {
  iterate<crypto::detail::mp::limb>(
      1000, "422c8e7a6227d7bca1350b3e2bb7279f7897b87bb6854b783c60e80311ae3079",
      "684cf59ba83309552800ef566f2f4d3c1c3887c49360e3875f2eb94d99532c51");
}

TEST_CASE("crypto x25519: Wycheproof, both limb widths") {
  CHECK_EQ(wycheproof<std::uint32_t>(), 518);
#if defined(__SIZEOF_INT128__)
  CHECK_EQ(wycheproof<std::uint64_t>(), 518);
#endif
}

TEST_CASE("crypto x25519: RFC 7748 6.1 key agreement through the key_exchange type") {
  const auto a = hex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
  const auto b = hex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");
  const auto alice = crypto::x25519::from_private(std::span<const std::byte, 32>(a.data(), 32));
  const auto bob = crypto::x25519::from_private(std::span<const std::byte, 32>(b.data(), 32));
  CHECK_EQ(to_hex(alice.public_key()),
           "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a");
  CHECK_EQ(to_hex(bob.public_key()),
           "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f");
  const auto k1 = alice.agree(bob.public_key());
  const auto k2 = bob.agree(alice.public_key());
  REQUIRE(k1.has_value() && k2.has_value());
  CHECK_EQ(to_hex(k1->view()), "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742");
  CHECK_EQ(to_hex(k2->view()), to_hex(k1->view()));
}

TEST_CASE("crypto x25519: agree refuses the all-zero output and wrong sizes") {
  int zero = 0;
  for (const auto& c : read_vectors("wycheproof_x25519.rsp")) {
    const auto k = hex(c["private"]);
    const auto me = crypto::x25519::from_private(std::span<const std::byte, 32>(k.data(), 32));
    const auto s = me.agree(hex(c["public"]));
    if (c["shared"] == std::string(64, '0')) {
      REQUIRE(!s.has_value());
      CHECK(s.error() == crypto::error::zero_shared_secret);
      ++zero;
    } else {
      REQUIRE(s.has_value());
      CHECK_EQ(to_hex(s->view()), c["shared"]);
    }
  }
  CHECK_EQ(zero, 31); // the ZeroSharedSecret cases
  const std::byte k[32] = {std::byte{1}};
  const auto me = crypto::x25519::from_private(std::span<const std::byte, 32>(k));
  const std::byte peer[33] = {std::byte{9}};
  CHECK(me.agree(std::span(peer, 31)).error() == crypto::error::invalid_public_key);
  CHECK(me.agree(std::span(peer, 33)).error() == crypto::error::invalid_public_key);
  CHECK(me.agree({}).error() == crypto::error::invalid_public_key);
}

TEST_CASE("crypto x25519: generated shares agree; a failing DRBG fails generate") {
  random::seeded_source src(42);
  auto drbg = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(src)});
  REQUIRE(drbg.has_value());
  auto a = crypto::x25519::generate(*drbg);
  auto b = crypto::x25519::generate(*drbg);
  REQUIRE(a.has_value() && b.has_value());
  CHECK(to_hex(a->public_key()) != to_hex(b->public_key()));
  const auto k1 = a->agree(b->public_key()), k2 = b->agree(a->public_key());
  REQUIRE(k1.has_value() && k2.has_value());
  CHECK_EQ(to_hex(k1->view()), to_hex(k2->view()));
  // A DRBG whose reseed fails: generate reports the entropy failure.
  struct dead {
    bool fill(std::span<std::byte> out) {
      if (!first)
        return false;
      first = false;
      for (auto& b : out)
        b = std::byte{1};
      return true;
    }
    bool first = true;
  } d;
  auto weak = crypto::hmac_drbg::instantiate(
      {.entropy = random::entropy_ref(d), .prediction_resistance = true});
  REQUIRE(weak.has_value());
  const auto g = crypto::x25519::generate(*weak);
  REQUIRE(!g.has_value());
  CHECK(g.error() == crypto::error::entropy_failure);
}
