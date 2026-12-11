// Ed25519 (RFC 8032) with both limb widths: the RFC's 7.1 vectors (keys and signatures),
// the Wycheproof set (malleable S, non-canonical encodings, small- and mixed-order keys),
// point decoding at its edges, and the signer contract.
#include "vectors.hpp"
#include <cstring>
#include <vtr/crypto/detail/ed25519.hpp>
#include <vtr/crypto/ed25519.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::crypto::detail;
using namespace vtr::crypto::testing;

namespace {

template <class L>
int rfc8032() {
  int n = 0;
  for (const auto& c : read_vectors("rfc8032_ed25519.rsp")) {
    const auto seed = hex(c["SECRET"]), msg = hex(c["MESSAGE"]);
    std::byte scalar[32], prefix[32], pub[32], sig[64];
    ed25519_expand<L>(scalar, prefix, pub, seed.data());
    CHECK_EQ(to_hex(pub), c["PUBLIC"]);
    ed25519_sign<L>(sig, scalar, prefix, pub, msg);
    CHECK_EQ(to_hex(sig), c["SIGNATURE"]);
    CHECK(ed25519_verify<L>(pub, msg, sig));
    ++n;
  }
  return n;
}

template <class L>
int wycheproof(int& accepted_acceptable) {
  int n = 0;
  accepted_acceptable = 0;
  for (const auto& c : read_vectors("wycheproof_ed25519.rsp")) {
    const auto pk = hex(c["publicKey.pk"]), msg = hex(c["msg"]), sig = hex(c["sig"]);
    const bool ok =
        pk.size() == 32 && sig.size() == 64 && ed25519_verify<L>(pk.data(), msg, sig.data());
    if (c["result"] == "acceptable")
      accepted_acceptable += ok;
    else
      CHECK_EQ(ok, c["result"] == "valid");
    // The public type agrees with the template.
    CHECK_EQ(crypto::ed25519::verify(pk, msg, sig), ok);
    ++n;
  }
  return n;
}

} // namespace

TEST_CASE("crypto ed25519: RFC 8032 7.1 keys and signatures, both limb widths") {
  CHECK_EQ(rfc8032<std::uint32_t>(), 5);
#if defined(__SIZEOF_INT128__)
  CHECK_EQ(rfc8032<std::uint64_t>(), 5);
#endif
}

TEST_CASE("crypto ed25519: Wycheproof, both limb widths") {
  int acc = 0;
  CHECK_EQ(wycheproof<std::uint32_t>(acc), 210);
  // The 29 acceptable cases are signatures under small- or mixed-order public keys; the
  // cofactorless equation accepts exactly these (README, Known hazards).
  CHECK_EQ(acc, 29);
#if defined(__SIZEOF_INT128__)
  CHECK_EQ(wycheproof<std::uint64_t>(acc), 210);
  CHECK_EQ(acc, 29);
#endif
}

TEST_CASE("crypto ed25519: decoding refuses y >= p, x = 0 with the sign bit, and non-squares") {
  using C = curve25519<>;
  typename C::point P;
  // y = p (non-canonical 0) and y = p + 1 (non-canonical 1).
  std::byte b[32];
  std::memset(b, 0xff, 32);
  b[0] = std::byte{0xed};
  b[31] = std::byte{0x7f};
  CHECK(!C::decode(P, b));
  b[0] = std::byte{0xee};
  CHECK(!C::decode(P, b));
  // y = 1 is the identity (x = 0): fine without the sign bit, refused with it.
  std::memset(b, 0, 32);
  b[0] = std::byte{1};
  CHECK(C::decode(P, b));
  b[31] = std::byte{0x80};
  CHECK(!C::decode(P, b));
  // y = 2 has no x on the curve.
  std::memset(b, 0, 32);
  b[0] = std::byte{2};
  CHECK(!C::decode(P, b));
  // The base point round-trips.
  std::byte enc[32];
  C::encode(enc, C::base());
  REQUIRE(C::decode(P, enc));
  std::byte again[32];
  C::encode(again, P);
  CHECK_EQ(to_hex(again), to_hex(enc));
  CHECK_EQ(to_hex(enc), "5866666666666666666666666666666666666666666666666666666666666666");
}

TEST_CASE("crypto ed25519: S >= L is refused (malleability), S = L - 1 is not") {
  const auto seed = hex("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60");
  const auto s =
      crypto::ed25519::signer::from_seed(std::span<const std::byte, 32>(seed.data(), 32));
  const std::byte msg[3] = {std::byte{1}, std::byte{2}, std::byte{3}};
  auto sig = s.sign(msg);
  REQUIRE(crypto::ed25519::verify(s.public_key(), msg, sig));
  // S + L is the same scalar modulo L: valid under a non-strict check, refused here.
  typename curve25519<>::fe S, Sl;
  mp::from_le(S.data(), curve25519<>::N, sig.data() + 32, 32);
  mp::add(Sl.data(), S.data(), curve25519<>::l.m.data(), curve25519<>::N);
  auto bad = sig;
  mp::to_le(bad.data() + 32, 32, Sl.data(), curve25519<>::N);
  CHECK(!crypto::ed25519::verify(s.public_key(), msg, bad));
  // Wrong sizes.
  CHECK(!crypto::ed25519::verify(s.public_key(), msg, std::span(sig.data(), 63)));
  CHECK(!crypto::ed25519::verify(std::span(s.public_key().data(), 31), msg, sig));
  // Every flipped bit of the signature and the key is refused.
  for (std::size_t i = 0; i < 64 * 8; ++i) {
    sig[i / 8] ^= std::byte(1u << (i % 8));
    CHECK(!crypto::ed25519::verify(s.public_key(), msg, sig));
    sig[i / 8] ^= std::byte(1u << (i % 8));
  }
  auto pk = s.public_key();
  for (std::size_t i = 0; i < 32 * 8; ++i) {
    pk[i / 8] ^= std::byte(1u << (i % 8));
    CHECK(!crypto::ed25519::verify(pk, msg, sig));
    pk[i / 8] ^= std::byte(1u << (i % 8));
  }
}

TEST_CASE("crypto ed25519: the scalar reduction modulo L at its edges") {
  using C = curve25519<std::uint32_t>;
  // 2^512 - 1 mod L and L itself (to 0), against Python's integers.
  std::byte all[64];
  std::memset(all, 0xff, 64);
  typename C::fe r;
  C::reduce_wide(r, all);
  std::byte out[32];
  mp::to_be(out, 32, r.data(), C::N);
  CHECK_EQ(to_hex(out), "0399411b7c309a3dceec73d217f5be65d00e1ba768859347a40611e3449c0f00");
  std::byte l[64] = {};
  mp::to_le(l, 32, C::l.m.data(), C::N);
  C::reduce_wide(r, l);
  CHECK(mp::zero_mask(r.data(), C::N) != 0);
}

TEST_CASE("crypto ed25519: generated signers; sign through the contract draws nothing") {
  random::seeded_source src(5);
  auto drbg = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(src)});
  REQUIRE(drbg.has_value());
  auto s = crypto::ed25519::signer::generate(*drbg);
  REQUIRE(s.has_value());
  const std::byte msg[2] = {std::byte{7}, std::byte{8}};
  const auto before = drbg->reseed_counter();
  const auto a = s->sign(*drbg, msg);
  REQUIRE(a.has_value());
  CHECK_EQ(drbg->reseed_counter(), before);
  CHECK(crypto::ed25519::verify(s->public_key(), msg, *a));
  CHECK_EQ(to_hex(*a), to_hex(s->sign(msg))); // deterministic
}
