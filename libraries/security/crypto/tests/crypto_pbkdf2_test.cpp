// PBKDF2 with HMAC: RFC 7914's two answers for SHA-256, two more of Python's hashlib (OpenSSL),
// the same in steps of any size, and what is left of the password's key afterwards.
#include "vectors.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/pbkdf2.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/testing/own_stack.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::crypto::testing;

namespace {

template <class H>
std::string key_hex(std::string_view password, std::string_view salt, std::uint32_t rounds,
                    std::size_t size) {
  std::vector<std::byte> out(size);
  crypto::pbkdf2<H>(out, password, salt, rounds);
  return to_hex(out);
}

} // namespace

TEST_CASE("crypto pbkdf2: the answers of RFC 7914 section 11") {
  CHECK_EQ(key_hex<crypto::sha256>("passwd", "salt", 1, 64),
           "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc"
           "49ca9cccf179b645991664b39d77ef317c71b845b1e30bd509112041d3a19783");
  CHECK_EQ(key_hex<crypto::sha256>("Password", "NaCl", 80000, 64),
           "4ddcd8f60b98be21830cee5ef22701f9641a4418d04c0414aeff08876b34ab56"
           "a1d425a1225833549adb841b51c9b3176a272bdebba1d078478f62b397f33c8d");
}

TEST_CASE("crypto pbkdf2: a password over a block, a key that ends within one, another hash") {
  CHECK_EQ(key_hex<crypto::sha256>(std::string(65, 'k'), "salt", 4096, 33),
           "086a5e38d0b7b7f410c26d4683b447a478a06e9a67272c0c00f0399a2670020608");
  CHECK_EQ(key_hex<crypto::sha512>("secret", "salt", 3, 100),
           "1e57e49cf72ef81b2818ac4a4b68c42482956730b34aa4ad6506707cd44d7d08f3fbd92575732a94cb7def"
           "f124ad2736cc9ae393a69241fbe15ae117e713d709754e7e630c9023573f70923f8765cebd5cd67e6a2e14"
           "6d995bda80c0f6bab06296309407");
}

TEST_CASE("crypto pbkdf2: nothing beside the key is written, and no room is no work") {
  std::array<std::byte, 40> out;
  out.fill(std::byte{0x5a});
  crypto::pbkdf2<crypto::sha256>(std::span(out).subspan(3, 33), "passwd", "salt", 1);
  CHECK_EQ(to_hex(std::span(out).first(4)), "5a5a5a55");
  CHECK_EQ(to_hex(std::span(out).last(5)), "495a5a5a5a");
  crypto::pbkdf2<crypto::sha256>({}, "passwd", "salt", 1);
}

TEST_CASE("crypto pbkdf2: a block in steps of any size is the same, and says when it is done") {
  std::array<std::byte, 32> whole;
  crypto::pbkdf2<crypto::sha256>(whole, "passwd", "salt", 100);
  for (const std::uint32_t most : {1u, 7u, 33u, 98u, 99u, 1000u}) {
    crypto::pbkdf2_block<crypto::sha256> block("passwd", "salt", 100);
    std::uint32_t steps = 1;
    for (; !block.step(most); ++steps)
      REQUIRE(steps < 100);
    CHECK_EQ(steps, (99 + most - 1) / most); // the first round is the constructor's
    CHECK(std::ranges::equal(block.result(), whole));
    CHECK(block.step(most)); // and does no more
    CHECK(std::ranges::equal(block.result(), whole));
  }
  crypto::pbkdf2_block<crypto::sha256> one("passwd", "salt", 1);
  CHECK(one.step(0));
}

TEST_CASE("crypto pbkdf2: no rounds, and a key that is asked for too early, end the program") {
  const auto [none, said] = vtr::testing::panics_with(
      [] { crypto::pbkdf2_block<crypto::sha256> block("passwd", "salt", 0); });
  CHECK(none);
  CHECK(said.contains("rounds > 0"));
  const auto [early, told] = vtr::testing::panics_with([] {
    crypto::pbkdf2_block<crypto::sha256> block("passwd", "salt", 3);
    block.step(1);
    (void)block.result();
  });
  CHECK(early);
  CHECK(told.contains("left_ == 0"));
}

#if defined(VTR_TESTING_OWN_STACK)
TEST_CASE("crypto pbkdf2: neither the key nor a round of it stays behind") {
  const std::string password = "a password that nobody else has";
  std::array<std::byte, 32> key;
  crypto::pbkdf2<crypto::sha256>(key, password, "salt", 2);
  // The first round, whose exclusive or with the key is the second.
  std::array<std::byte, 32> first;
  crypto::pbkdf2<crypto::sha256>(first, password, "salt", 1);
  std::array<std::byte, 32> second;
  for (std::size_t i = 0; i < second.size(); ++i)
    second[i] = first[i] ^ key[i];

  vtr::testing::own_stack stack;
  std::array<std::byte, 32> out; // not on that stack
  auto work = [&] { crypto::pbkdf2<crypto::sha256>(out, password, "salt", 2); };
  stack.run(work);
  REQUIRE(out == key);
  CHECK(!stack.holds(key));
  CHECK(!stack.holds(first));
  CHECK(!stack.holds(second));
}
#endif

TEST_CASE("crypto pbkdf2: a block that is gone has left zeros where it was") {
  using block = crypto::pbkdf2_block<crypto::sha256>;
  std::array<std::byte, 32> key;
  crypto::pbkdf2<crypto::sha256>(key, "passwd", "salt", 5);
  alignas(block) std::byte place[sizeof(block)];
  auto* const made = ::new (static_cast<void*>(place)) block("passwd", "salt", 5);
  REQUIRE(made->step(5));
  const auto holds = [&] {
    // Read as the memory it is, which the compiler may not take for dead.
    std::byte seen[sizeof place];
    const volatile std::byte* from = place;
    for (std::size_t i = 0; i < sizeof seen; ++i)
      seen[i] = from[i];
    return std::ranges::search(seen, key).size() != 0;
  };
  REQUIRE(holds());
  made->~block();
  CHECK(!holds());
}
