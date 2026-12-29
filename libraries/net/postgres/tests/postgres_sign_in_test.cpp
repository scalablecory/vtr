// SCRAM-SHA-256 from the client's side (sign_in.hpp), against RFC 7677's own example.
#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vtr/postgres/sign_in.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using std::string_view_literals::operator""sv;
using postgres::scram_keys;
using postgres::sign_in;

namespace {
// The example's nonce, rOprNGfwEbeRWgbNEkqO, before it was written as text.
constexpr sign_in::nonce our_nonce = [] {
  constexpr unsigned char bytes[] = {0xac, 0xea, 0x6b, 0x34, 0x67, 0xf0, 0x11, 0xb7,
                                     0x91, 0x5a, 0x06, 0xcd, 0x12, 0x4a, 0x8e};
  sign_in::nonce out;
  std::ranges::transform(bytes, out.begin(), [](unsigned char one) { return std::byte{one}; });
  return out;
}();
constexpr auto challenge = "r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,"
                           "s=W22ZaJ0SNY7soEsUEjb6gQ==,i=4096"sv;
constexpr auto good_end = "v=6rriTRBi23WpRR/wtup+mMhUZUn/dB5nLTJRsjl95G4="sv;

bool takes(std::string_view text) {
  scram_keys keys;
  sign_in in("user", "pencil", keys, our_nonce);
  return in.take_challenge(text);
}
std::string with(std::string_view behind_our_nonce) {
  return "r=rOprNGfwEbeRWgbNEkqO" + std::string(behind_our_nonce);
}
} // namespace

TEST_CASE("postgres: RFC 7677's example signs in, and the server proves itself") {
  scram_keys keys;
  sign_in in("user", "pencil", keys, our_nonce);
  CHECK_EQ(in.first(), "n,,n=user,r=rOprNGfwEbeRWgbNEkqO"sv);
  REQUIRE(in.take_challenge(challenge));
  int steps = 1;
  while (!in.derive(1000))
    ++steps;
  CHECK_EQ(steps, 5);
  CHECK_EQ(in.proof(), "c=biws,r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,"
                       "p=dHzbZapWIk4jUhN+Ute9ytag9zjfMHgsqmmiz7AndVQ="sv);
  CHECK(in.is_the_server(good_end));
  CHECK(!in.is_the_server("v=6rriTRBi23WpRR/wtup+mMhUZUn/dB5nLTJRsjl95G5="));
  CHECK(!in.is_the_server("v=7rriTRBi23WpRR/wtup+mMhUZUn/dB5nLTJRsjl95G4="));
  CHECK(!in.is_the_server("v="));
  CHECK(!in.is_the_server("e=invalid-proof"));
  CHECK(!in.is_the_server(""));

  // The same salt and rounds again: no work, and the same proof.
  sign_in again("user", "pencil", keys, our_nonce);
  REQUIRE(again.take_challenge(challenge));
  CHECK(again.derive(0));
  CHECK(again.proof().ends_with("p=dHzbZapWIk4jUhN+Ute9ytag9zjfMHgsqmmiz7AndVQ="));

  // Another number of rounds, and another salt: the kept keys are not for these. The first
  // round is done with the challenge.
  sign_in other("user", "pencil", keys, our_nonce);
  REQUIRE(other.take_challenge(with("x,s=W22ZaJ0SNY7soEsUEjb6gQ==,i=4097")));
  CHECK(!other.derive(4095));
  sign_in salted("user", "pencil", keys, our_nonce);
  REQUIRE(salted.take_challenge(with("x,s=X22ZaJ0SNY7soEsUEjb6gQ==,i=4096")));
  CHECK(!salted.derive(4094));
}

TEST_CASE("postgres: two starts at once that share their keys do not mix them up") {
  scram_keys keys;
  sign_in first("user", "pencil", keys, our_nonce);
  REQUIRE(first.take_challenge(challenge));
  REQUIRE(first.derive(5000));
  // One takes the kept keys, and before it proves itself another start keeps those of another
  // salt: the server had been told a new password between the two.
  sign_in again("user", "pencil", keys, our_nonce);
  REQUIRE(again.take_challenge(challenge));
  REQUIRE(again.derive(1));
  sign_in salted("user", "pencil", keys, our_nonce);
  REQUIRE(salted.take_challenge(with("x,s=X22ZaJ0SNY7soEsUEjb6gQ==,i=2")));
  REQUIRE(salted.derive(5000));
  CHECK(again.proof().ends_with("p=dHzbZapWIk4jUhN+Ute9ytag9zjfMHgsqmmiz7AndVQ="));
  CHECK(again.is_the_server(good_end));
}

TEST_CASE("postgres: a name's comma and equals sign are written as RFC 5802 says") {
  scram_keys keys;
  const sign_in in("a,b=c", "", keys, our_nonce);
  CHECK_EQ(in.first(), "n,,n=a=2Cb=3Dc,r=rOprNGfwEbeRWgbNEkqO"sv);
  const std::string longest(sign_in::most_user, ',');
  sign_in full(longest, "", keys, our_nonce);
  const std::string nonce(sign_in::most_challenge - 22 - 11, 'x');
  REQUIRE(full.take_challenge(with(nonce + ",s=AAAA,i=1")));
  REQUIRE(full.derive(1));
  CHECK(full.proof().starts_with("c=biws,r=rOprNGfwEbeRWgbNEkqOx"));
}

TEST_CASE("postgres: a challenge that is no answer, or asks for too much, is refused") {
  CHECK(takes(with("x,s=AAAA,i=4096")));
  CHECK(takes(with("x,s=AAAA,i=4096,z=later")));
  CHECK(!takes("r=anotherNonceAltogether,s=AAAA,i=4096"));
  CHECK(!takes(""));
  CHECK(!takes("m=needed,r=rOprNGfwEbeRWgbNEkqOx,s=AAAA,i=4096"));
  CHECK(!takes(with("x,i=4096")));
  CHECK(!takes(with("x,s=,i=4096")));
  CHECK(!takes(with("x,s=AAA,i=4096")));
  CHECK(!takes(with("x,s=A===,i=4096")));
  CHECK(!takes(with("x,s=AB==,i=4096"))); // bits left over
  CHECK(!takes(with("x,s=A-AA,i=4096")));
  CHECK(takes(with("x,s=" + std::string(84, 'A') + "AA==,i=1")));
  CHECK(!takes(with("x,s=" + std::string(84, 'A') + "AAA=,i=1"))); // 65 bytes of salt
  CHECK(!takes(with("x,s=AAAA,i=0")));
  CHECK(!takes(with("x,s=AAAA,i=01")));
  CHECK(!takes(with("x,s=AAAA,i=-1")));
  CHECK(!takes(with("x,s=AAAA")));
  CHECK(takes(with("x,s=AAAA,i=10000000")));
  CHECK(!takes(with("x,s=AAAA,i=10000001")));
  CHECK(!takes(with("x,s=AAAA,i=99999999999999999999")));
  CHECK(!takes(with("\x01,s=AAAA,i=1")));
  CHECK(!takes(with(std::string(1100, 'x') + ",s=AAAA,i=1")));
}
