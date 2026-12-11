// Self-encrypted tickets (ticket.hpp): the sealed state's encoding and its refusals, and
// ticket_keys (AES-256-GCM under a counter nonce that is also the AAD, a current and a
// previous key).
#include "harness.hpp"
#include <cstring>
#include <set>
#include <string>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/ticket.hpp>

using namespace vtr;
using namespace vtr::tls;
using namespace vtr::tls::testing;

namespace {

ticket_state sample() {
  ticket_state t;
  t.suite = 0x1302;
  t.issued_ms = 0x0102030405060708ull;
  t.lifetime = 7200;
  t.age_add = 0xa1b2c3d4;
  for (std::size_t i = 0; i < 48; ++i)
    t.psk.data()[i] = static_cast<std::byte>(i + 1);
  t.psk_size = 48;
  return t;
}

bytes sealed(ticket_keys<>& k, const bytes& plain) {
  bytes out(plain.size() + ticket_keys<>::overhead);
  const std::size_t n = k.seal(plain, out);
  out.resize(n);
  return out;
}

} // namespace

TEST_CASE("ticket state: encoded and decoded field for field") {
  const ticket_state t = sample();
  bytes buf(max_ticket_state);
  const std::size_t n = encode_ticket_state(t, buf);
  CHECK_EQ(n, max_ticket_state);
  CHECK_EQ(to_hex(std::span(buf).first(20)), "011302010203040506070800001c20a1b2c3d430");
  auto d = decode_ticket_state(std::span(buf).first(n));
  REQUIRE(d.has_value());
  CHECK_EQ(d->suite, t.suite);
  CHECK_EQ(d->issued_ms, t.issued_ms);
  CHECK_EQ(d->lifetime, t.lifetime);
  CHECK_EQ(d->age_add, t.age_add);
  CHECK_EQ(d->psk_size, 48u);
  CHECK_EQ(to_hex(d->psk.view()), to_hex(t.psk.view()));
}

TEST_CASE("ticket state: anything else is refused") {
  const ticket_state t = sample();
  bytes buf(max_ticket_state);
  const std::size_t n = encode_ticket_state(t, buf);
  REQUIRE(n == max_ticket_state);
  CHECK(!decode_ticket_state(std::span(buf).first(19)).has_value()); // short
  CHECK(!decode_ticket_state(std::span(buf).first(n - 1)).has_value()); // the PSK cut
  bytes longer = buf;
  longer.push_back(std::byte{0});
  CHECK(!decode_ticket_state(longer).has_value()); // trailing bytes
  bytes v = buf;
  v[0] = std::byte{2};
  CHECK(!decode_ticket_state(v).has_value()); // another version
  bytes big = buf;
  big[19] = std::byte{49};
  big.push_back(std::byte{0});
  CHECK(!decode_ticket_state(big).has_value()); // a PSK over 48 bytes
  ticket_state wrong = sample();
  wrong.psk_size = 49;
  CHECK_EQ(encode_ticket_state(wrong, buf), 0u);
  CHECK_EQ(encode_ticket_state(t, std::span(buf).first(n - 1)), 0u); // no room
  ticket_state small = sample();
  small.psk_size = 32;
  CHECK_EQ(encode_ticket_state(small, buf), 52u);
  CHECK(decode_ticket_state(std::span(buf).first(52)).has_value());
}

TEST_CASE("ticket keys: no key seals nothing; a sealed ticket opens to its plaintext") {
  seeded_drbg rng(5);
  ticket_keys<> k;
  const bytes plain(52, std::byte{0x33});
  bytes out(200);
  CHECK_EQ(k.seal(plain, out), 0u);
  CHECK_EQ(k.stats().exhausted, 1u);
  REQUIRE(k.rotate(rng));
  const bytes t = sealed(k, plain);
  CHECK_EQ(t.size(), plain.size() + 28);
  bytes back(64);
  CHECK_EQ(k.open(t, back), plain.size());
  CHECK_EQ(to_hex(std::span(back).first(plain.size())), to_hex(plain));
  CHECK_EQ(k.stats().sealed, 1u);
  CHECK_EQ(k.stats().opened, 1u);
  CHECK_EQ(k.seal(plain, std::span(out).first(plain.size() + 27)), 0u); // no room
  CHECK_EQ(k.open(t, std::span(back).first(plain.size() - 1)), 0u);    // no room
}

TEST_CASE("ticket keys: each ticket has its own nonce: the key's id, then a counter") {
  seeded_drbg rng(6);
  ticket_keys<> k;
  REQUIRE(k.rotate(rng));
  const bytes plain(20, std::byte{1});
  std::set<std::string> nonces;
  for (int i = 0; i < 5; ++i) {
    const bytes t = sealed(k, plain);
    CHECK_EQ(to_hex(std::span(t).first(4)), "00000000");
    CHECK_EQ(crypto::load_be64(t.data() + 4), static_cast<std::uint64_t>(i));
    nonces.insert(to_hex(std::span(t).first(12)));
  }
  CHECK_EQ(nonces.size(), 5u);
  REQUIRE(k.rotate(rng));
  const bytes t = sealed(k, plain);
  CHECK_EQ(to_hex(std::span(t).first(12)), "000000010000000000000000");
}

TEST_CASE("ticket keys: every changed byte, including the nonce (the AAD), is refused") {
  seeded_drbg rng(7);
  ticket_keys<> k;
  REQUIRE(k.rotate(rng));
  const bytes plain(30, std::byte{9});
  const bytes t = sealed(k, plain);
  bytes back(64);
  for (std::size_t i = 0; i < t.size(); ++i) {
    bytes m = t;
    m[i] ^= std::byte{0x01};
    CHECK_EQ(k.open(m, back), 0u);
  }
  CHECK_EQ(k.stats().refused, t.size());
  CHECK_EQ(k.open(std::span(t).first(ticket_keys<>::overhead - 1), back), 0u); // short
  CHECK(k.open(t, back) == plain.size());
}

TEST_CASE("ticket keys: the previous key still opens; the one before it does not") {
  seeded_drbg rng(8);
  ticket_keys<> k;
  REQUIRE(k.rotate(rng));
  const bytes plain(16, std::byte{2});
  const bytes first = sealed(k, plain);
  bytes back(64);
  REQUIRE(k.rotate(rng));
  const bytes second = sealed(k, plain);
  CHECK_EQ(k.open(first, back), plain.size());
  CHECK_EQ(k.open(second, back), plain.size());
  REQUIRE(k.rotate(rng));
  CHECK_EQ(k.open(first, back), 0u);
  CHECK_EQ(k.open(second, back), plain.size());
  CHECK_EQ(k.stats().rotations, 3u);
}

TEST_CASE("ticket keys: a generator that fails changes nothing") {
  struct failing {
    bool generate(std::span<std::byte>) { return false; }
  } bad;
  seeded_drbg rng(9);
  ticket_keys<> k;
  REQUIRE(k.rotate(rng));
  const bytes plain(16, std::byte{3});
  const bytes t = sealed(k, plain);
  CHECK(!k.rotate(bad));
  bytes back(64);
  CHECK_EQ(k.open(t, back), plain.size());
  CHECK_EQ(k.stats().rotations, 1u);
}

TEST_CASE("ticket_ref: none by default; it forwards to the sealer") {
  ticket_ref none;
  CHECK(!none);
  seeded_drbg rng(10);
  ticket_keys<> k;
  REQUIRE(k.rotate(rng));
  ticket_ref r(k);
  CHECK(static_cast<bool>(r));
  const bytes plain(10, std::byte{4});
  bytes out(64), back(64);
  const std::size_t n = r.seal(plain, out);
  CHECK_EQ(n, plain.size() + 28);
  CHECK_EQ(r.open(std::span(out).first(n), back), plain.size());
}
