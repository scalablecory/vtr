// HMAC_DRBG (SP 800-90A 10.1.2) against the NIST CAVP HMAC_DRBG files (SHA-256 sections,
// with and without prediction resistance), and its use of the entropy source: what it
// reads, when it reseeds, and what happens when the source fails.
#include "vectors.hpp"
#include <cstring>
#include <type_traits>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::crypto::testing;

namespace {

// Hands out a script of bytes; fails when it runs out or when told to.
struct scripted_source {
  std::vector<std::byte> data;
  std::size_t at = 0;
  bool fail = false;
  int calls = 0;
  bool fill(std::span<std::byte> out) {
    ++calls;
    if (fail || data.size() - at < out.size())
      return false;
    std::memcpy(out.data(), data.data() + at, out.size());
    at += out.size();
    return true;
  }
};

void append(std::vector<std::byte>& v, const std::vector<std::byte>& more) {
  v.insert(v.end(), more.begin(), more.end());
}

} // namespace

// The entropy source has no default: a configuration without one does not compile.
static_assert(!std::is_default_constructible_v<crypto::hmac_drbg_config>);
static_assert(!std::is_copy_constructible_v<crypto::hmac_drbg>);

TEST_CASE("crypto drbg: CAVP HMAC_DRBG SHA-256, no prediction resistance, with reseed") {
  int n = 0;
  for (const auto& c : read_vectors("HMAC_DRBG_pr_false.rsp")) {
    REQUIRE(c.group.count("SHA-256") == 1);
    scripted_source src;
    append(src.data, hex(c["EntropyInput"]));
    append(src.data, hex(c["Nonce"]));
    append(src.data, hex(c["EntropyInputReseed"]));
    const auto pers = hex(c["PersonalizationString"]);
    auto d = crypto::hmac_drbg::instantiate(
        {.entropy = random::entropy_ref(src), .personalization = pers});
    REQUIRE(d.has_value());
    REQUIRE(d->reseed(hex(c["AdditionalInputReseed"])));
    std::vector<std::byte> out(hex(c["ReturnedBits"]).size());
    REQUIRE(d->generate(out, hex(c["AdditionalInput"])));
    REQUIRE(d->generate(out, hex(c["AdditionalInput#2"])));
    CHECK_EQ(to_hex(out), c["ReturnedBits"]);
    CHECK_EQ(src.at, src.data.size());
    CHECK_EQ(d->reseed_counter(), 3u);
    ++n;
  }
  CHECK_EQ(n, 64);
}

TEST_CASE("crypto drbg: CAVP HMAC_DRBG SHA-256 with prediction resistance") {
  int n = 0;
  for (const auto& c : read_vectors("HMAC_DRBG_pr_true.rsp")) {
    REQUIRE(c.group.count("SHA-256") == 1);
    scripted_source src;
    append(src.data, hex(c["EntropyInput"]));
    append(src.data, hex(c["Nonce"]));
    append(src.data, hex(c["EntropyInputPR"]));
    append(src.data, hex(c["EntropyInputPR#2"]));
    const auto pers = hex(c["PersonalizationString"]);
    auto d = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(src),
                                             .personalization = pers,
                                             .prediction_resistance = true});
    REQUIRE(d.has_value());
    std::vector<std::byte> out(hex(c["ReturnedBits"]).size());
    REQUIRE(d->generate(out, hex(c["AdditionalInput"])));
    REQUIRE(d->generate(out, hex(c["AdditionalInput#2"])));
    CHECK_EQ(to_hex(out), c["ReturnedBits"]);
    CHECK_EQ(src.at, src.data.size()); // one reseed per request
    ++n;
  }
  CHECK_EQ(n, 64);
}

TEST_CASE("crypto drbg: instantiate reads 48 bytes and fails with the source") {
  scripted_source src;
  src.data.assign(47, std::byte{1});
  auto d = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(src)});
  REQUIRE(!d.has_value());
  CHECK(d.error() == crypto::error::entropy_failure);
  src.data.assign(48, std::byte{1});
  src.at = 0;
  CHECK(crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(src)}).has_value());
  CHECK_EQ(src.at, 48u);
}

TEST_CASE("crypto drbg: reseeds itself after reseed_interval requests") {
  scripted_source src;
  src.data.assign(48 + 32 * 3, std::byte{7});
  auto d =
      crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(src), .reseed_interval = 2});
  REQUIRE(d.has_value());
  std::byte out[16];
  REQUIRE(d->generate(out)); // counter 1
  REQUIRE(d->generate(out)); // counter 2
  CHECK_EQ(src.at, 48u);
  REQUIRE(d->generate(out)); // counter 3 > 2: reseeds first
  CHECK_EQ(src.at, 80u);
  CHECK_EQ(d->reseed_counter(), 2u);
}

TEST_CASE("crypto drbg: a failed reseed leaves the output and the state untouched") {
  scripted_source src;
  src.data.assign(48 + 32, std::byte{3});
  auto a =
      crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(src), .reseed_interval = 1});
  REQUIRE(a.has_value());
  std::byte out[40], expect[40];
  REQUIRE(a->generate(out));
  src.fail = true;
  std::memset(out, 0xa5, sizeof out);
  CHECK(!a->generate(out)); // needs a reseed; the source fails
  for (auto b : out)
    CHECK(b == std::byte{0xa5});
  CHECK(!a->reseed());
  // The source recovers: the next request reseeds and gives what a generator that never
  // saw the failure gives.
  src.fail = false;
  REQUIRE(a->generate(out));
  scripted_source src2;
  src2.data.assign(48 + 32, std::byte{3});
  auto b =
      crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(src2), .reseed_interval = 1});
  REQUIRE(b->generate(expect));
  REQUIRE(b->generate(expect));
  CHECK(std::memcmp(out, expect, sizeof out) == 0);
}

TEST_CASE("crypto drbg: requests above 2^19 bits are refused, untouched") {
  scripted_source src;
  src.data.assign(48, std::byte{1});
  auto d = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(src)});
  REQUIRE(d.has_value());
  std::vector<std::byte> big(crypto::hmac_drbg::max_request + 1, std::byte{0x5a});
  CHECK(!d->generate(big));
  for (auto b : big)
    if (b != std::byte{0x5a})
      CHECK(false);
  big.pop_back();
  CHECK(d->generate(big));
}

TEST_CASE("crypto drbg: outputs differ per request and per personalization; moves carry state") {
  scripted_source s1, s2;
  s1.data.assign(48, std::byte{9});
  s2.data.assign(48, std::byte{9});
  const std::byte label[3] = {std::byte{'a'}, std::byte{'b'}, std::byte{'c'}};
  auto a = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(s1)});
  auto b = crypto::hmac_drbg::instantiate(
      {.entropy = random::entropy_ref(s2), .personalization = label});
  REQUIRE(a.has_value() && b.has_value());
  std::byte x[32], y[32], z[32];
  REQUIRE(a->generate(x));
  REQUIRE(a->generate(y));
  REQUIRE(b->generate(z));
  CHECK(std::memcmp(x, y, 32) != 0);
  CHECK(std::memcmp(x, z, 32) != 0);
  crypto::hmac_drbg moved = std::move(*a);
  REQUIRE(moved.generate(z));
  CHECK(std::memcmp(y, z, 32) != 0);
  CHECK_EQ(moved.reseed_counter(), 4u);
}

// Review P10C-1: a moved-from generator held K = V = 0 and kept generating that fixed
// stream. Both the source and the destination are checked, for construction and
// assignment.
TEST_CASE("crypto drbg: a moved-from generator refuses to generate and to reseed") {
  scripted_source s1, s2;
  s1.data.assign(48 + 32 * 4, std::byte{9});
  s2.data.assign(48 + 32 * 4, std::byte{4});
  auto a = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(s1)});
  auto b = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(s2)});
  REQUIRE(a.has_value() && b.has_value());
  std::byte out[32];
  crypto::hmac_drbg taken = std::move(*a);
  std::memset(out, 0xa5, sizeof out);
  CHECK(!a->generate(out));
  for (auto x : out)
    CHECK(x == std::byte{0xa5});
  CHECK(!a->reseed());
  CHECK_EQ(s1.at, 48u); // the dead generator does not draw on the source
  CHECK_EQ(a->reseed_counter(), 0u);
  CHECK(taken.generate(out));
  CHECK_EQ(taken.reseed_counter(), 2u);

  taken = std::move(*b);
  CHECK(!b->generate(out));
  CHECK(!b->reseed());
  CHECK_EQ(s2.at, 48u);
  CHECK(taken.generate(out));
  CHECK_EQ(taken.reseed_counter(), 2u);
  // A dead generator brought back by assignment works again.
  *a = std::move(taken);
  CHECK(a->generate(out));
  CHECK(!taken.generate(out)); // NOLINT(bugprone-use-after-move): the behaviour under test
}

// Review P10C-14 (M15): a reseed_interval of 0 is clamped to 1, so the first request is
// served from the instantiation seed and the second reseeds.
TEST_CASE("crypto drbg: a reseed_interval of 0 is clamped to 1") {
  scripted_source src;
  src.data.assign(48 + 32 * 2, std::byte{7});
  auto d =
      crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(src), .reseed_interval = 0});
  REQUIRE(d.has_value());
  std::byte out[16];
  REQUIRE(d->generate(out));
  CHECK_EQ(src.at, 48u);
  REQUIRE(d->generate(out));
  CHECK_EQ(src.at, 80u);
}
