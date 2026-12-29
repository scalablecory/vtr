// Keys that cannot be empty, signing with a source of chance, hmac::verify, text as input,
// hexadecimal, and the texts of the errors.
#include "sources.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <new>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/base64.hpp>
#include <vtr/crypto/box.hpp>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/crypto/ed25519.hpp>
#include <vtr/crypto/hex.hpp>
#include <vtr/crypto/hmac.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/testing/own_stack.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using crypto::ecdsa_p256_sha256;
using crypto::ecdsa_p384_sha384;
using crypto::ed25519;
using crypto::error;
using crypto::hex;

namespace {

template <std::size_t N>
std::array<std::byte, N> bytes_from(std::string_view digits) {
  const auto b = crypto::from_hex<N>(digits);
  REQUIRE(b);
  return *b;
}

template <class Key>
bool refused(std::span<const std::byte> kept) {
  try {
    (void)Key::from_bytes(kept);
  } catch (const invalid_argument& e) {
    return e.is(error::invalid_private_key);
  }
  return false;
}

// The code with which `f` throws io_failure; `request_too_large`, which nothing here throws,
// when it does not.
template <class F>
error failure_of(F&& f) {
  try {
    f();
  } catch (const io_failure& e) {
    for (const error why : {error::entropy_failure, error::retries_exhausted})
      if (e.is(why))
        return why;
  }
  return error::request_too_large;
}

template <class Key>
void check_key() {
  static_assert(!std::is_default_constructible_v<Key>);
  static_assert(!std::is_constructible_v<Key, std::span<const std::byte, Key::size_bytes>>);
  auto chance = counting_source();
  Key first = Key::generate(chance);
  CHECK(std::ranges::equal(first.view(), std::span(chance.script).first(Key::size_bytes)));
  const Key moved = std::move(first);
  // NOLINTNEXTLINE(bugprone-use-after-move): a move leaves a key
  CHECK(std::ranges::equal(moved.view(), first.view()));
  CHECK(std::ranges::equal(Key::from_bytes(moved.view()).view(), moved.view()));

  const std::vector<std::byte> kept(moved.view().begin(), moved.view().end());
  std::vector<std::byte> longer = kept;
  longer.push_back(std::byte{1});
  CHECK(refused<Key>({}));
  CHECK(refused<Key>(std::span(kept).first(Key::size_bytes - 1)));
  CHECK(refused<Key>(longer));
  CHECK(refused<Key>(std::vector<std::byte>(Key::size_bytes)));

  chance.good = chance.draws;
  CHECK(failure_of([&] { (void)Key::generate(chance); }) == error::entropy_failure);
  scripted_source zeros{.script = {std::byte{}}};
  CHECK(failure_of([&] { (void)Key::generate(zeros); }) == error::retries_exhausted);
  // Zeros once are passed over.
  scripted_source late{.script = std::vector<std::byte>(Key::size_bytes)};
  late.script.resize(2 * Key::size_bytes, std::byte{5});
  CHECK(Key::generate(late).view()[0] == std::byte{5});

  // The bytes are gone when the key is.
  alignas(Key) std::byte place[sizeof(Key)];
  Key* k = new (place) Key(moved);
  CHECK(std::ranges::any_of(place, [](std::byte b) { return b != std::byte{}; }));
  std::destroy_at(k);
  __asm__ volatile("" : : "r"(place) : "memory");
  CHECK(std::ranges::all_of(place, [](std::byte b) { return b == std::byte{}; }));
}

// n of `S`'s group and its neighbours: only 0 < d < n is a key.
template <class S, std::size_t N>
void check_range(std::string_view order) {
  auto n = bytes_from<N>(order);
  CHECK(refused<typename S::key>(n));
  auto below = n, above = n;
  below[N - 1] = static_cast<std::byte>(std::to_integer<int>(n[N - 1]) - 1);
  above[N - 1] = static_cast<std::byte>(std::to_integer<int>(n[N - 1]) + 1);
  CHECK(!refused<typename S::key>(below));
  CHECK(refused<typename S::key>(above));
  std::array<std::byte, N> one{};
  one[N - 1] = std::byte{1};
  CHECK(!refused<typename S::key>(one));
}

template <class S>
void check_signing() {
  auto chance = counting_source();
  const auto key = S::key::generate(chance);
  const typename S::signer signer(key);
  CHECK(signer.public_key() == S::signer::from_private(key.view())->public_key());
  const std::size_t before = chance.delivered;
  const auto one = signer.sign(chance, "pay 5"), two = signer.sign(chance, "pay 5");
  CHECK(chance.delivered - before == 2 * S::scalar_size);
  CHECK(S::verify(signer.public_key(), "pay 5", one.view()));
  CHECK(S::verify(signer.public_key(), "pay 5", two.view()));
  CHECK(!S::verify(signer.public_key(), "pay 6", one.view()));
  CHECK(!std::ranges::equal(one.view(), two.view()));
  chance.good = chance.draws;
  CHECK(failure_of([&] { (void)signer.sign(chance, "pay 5"); }) == error::entropy_failure);
}

} // namespace

TEST_CASE("key: made or kept, never empty, and refused when it is none") {
  check_key<crypto::box::key>();
  check_key<ed25519::key>();
  check_key<ecdsa_p256_sha256::key>();
  check_key<ecdsa_p384_sha384::key>();
}

TEST_CASE("key: one scheme's key is not another's") {
  static_assert(!std::is_convertible_v<ed25519::key, crypto::box::key>);
  static_assert(!std::is_constructible_v<ed25519::signer, crypto::box::key>);
  static_assert(!std::is_constructible_v<ecdsa_p256_sha256::signer, ed25519::key>);
  static_assert(!std::is_constructible_v<crypto::box, ed25519::key, scripted_source&>);
  static_assert(std::is_constructible_v<crypto::box, crypto::box::key, scripted_source&>);
}

TEST_CASE("key: ECDSA takes 0 < d < n") {
  check_range<ecdsa_p256_sha256, 32>(
      "ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551");
  check_range<ecdsa_p384_sha384, 48>("ffffffffffffffffffffffffffffffffffffffffffffffff"
                                     "c7634d81f4372ddf581a0db248b0a77aecec196accc52973");
}

// RFC 8032 7.1, test 2.
TEST_CASE("key: an Ed25519 signer of a kept key signs as RFC 8032 does") {
  const auto key = ed25519::key::from_bytes(
      bytes_from<32>("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb"));
  const ed25519::signer signer(key);
  CHECK(hex(signer.public_key()).view() ==
        "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c");
  const auto signature = signer.sign("\x72");
  CHECK(hex(signature).view() ==
        "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
        "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00");
  CHECK(ed25519::verify(signer.public_key(), "\x72", signature));
  CHECK(!ed25519::verify(signer.public_key(), "\x73", signature));
}

TEST_CASE("ecdsa: signs with bytes straight from a source, or throws") {
  check_signing<ecdsa_p256_sha256>();
  check_signing<ecdsa_p384_sha384>();
}

// RFC 4231, test case 2.
TEST_CASE("hmac: verify takes the whole tag of a real secret, and nothing else") {
  using mac = crypto::hmac<crypto::sha256>;
  const std::string_view message = "what do ya want for nothing?";
  auto tag = mac::mac("Jefe", message);
  CHECK(hex(tag).view() == "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
  CHECK(mac::verify("Jefe", message, tag));
  CHECK(!mac::verify("Jefa", message, tag));
  CHECK(!mac::verify("Jefe", "what do ya want for nothing!", tag));
  for (std::size_t bit = 0; bit < 256; ++bit) {
    tag[bit / 8] ^= std::byte{1} << (bit % 8);
    CHECK(!mac::verify("Jefe", message, tag));
    tag[bit / 8] ^= std::byte{1} << (bit % 8);
  }
  for (std::size_t n = 0; n < tag.size(); ++n)
    CHECK(!mac::verify("Jefe", message, std::span(tag).first(n)));
  // Anybody makes the tag of an empty secret.
  CHECK(!mac::verify("", message, mac::mac("", message)));
  CHECK(!mac::verify({}, message, mac::mac("", message)));
}

#if defined(VTR_TESTING_OWN_STACK)
// Each operation on a stack of its own, which is searched for what it had to erase.
TEST_CASE("key: nothing secret stays on the stack") {
  const auto source = counting_source();
  const auto secret_bytes = [&](std::size_t from, std::size_t n) {
    return std::span(source.script).subspan(from, n);
  };
  {
    testing::own_stack stack;
    auto chance = source;
    auto work = [&] { (void)ecdsa_p256_sha256::key::generate(chance); };
    stack.run(work);
    CHECK(chance.delivered == 32);
    CHECK(!stack.holds(secret_bytes(0, 32)));
  }
  {
    testing::own_stack stack;
    bool taken = false;
    auto work = [&] { taken = !crypto::box::key::from_bytes(secret_bytes(0, 32)).view().empty(); };
    stack.run(work);
    CHECK(taken);
    CHECK(!stack.holds(secret_bytes(0, 32)));
  }
  {
    // The bytes that make the signature's nonce give the private key away.
    testing::own_stack stack;
    auto chance = source;
    const ecdsa_p256_sha256::signer signer(ecdsa_p256_sha256::key::generate(chance));
    auto work = [&] { (void)signer.sign(chance, "pay 5"); };
    stack.run(work);
    CHECK(chance.delivered == 64);
    CHECK(!stack.holds(secret_bytes(32, 32)));
    CHECK(!stack.holds(secret_bytes(0, 32)));
  }
  {
    // The right tag, for whoever sent a wrong one.
    using mac = crypto::hmac<crypto::sha256>;
    const auto right = mac::mac("Jefe", "pay 5");
    const std::array<std::byte, 32> wrong{};
    testing::own_stack stack;
    bool good = true;
    auto work = [&] { good = mac::verify("Jefe", "pay 5", wrong); };
    stack.run(work);
    CHECK(!good);
    CHECK(!stack.holds(right));
  }
}
#endif

TEST_CASE("text: a literal, a string and bytes are the same input") {
  using crypto::sha256;
  const std::string string = "abc";
  const std::array<std::byte, 3> bytes{std::byte{'a'}, std::byte{'b'}, std::byte{'c'}};
  const unsigned char unsigned_chars[] = {'a', 'b', 'c'};
  const char* none = nullptr;
  // FIPS 180-4's example.
  CHECK(hex(sha256::hash("abc")).view() ==
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  const auto digest = sha256::hash("abc");
  CHECK(sha256::hash(string) == digest);
  CHECK(sha256::hash(std::string_view(string)) == digest);
  CHECK(sha256::hash(string.c_str()) == digest);
  CHECK(sha256::hash(bytes) == digest);
  CHECK(sha256::hash(crypto::input(unsigned_chars).view()) == digest);
  CHECK(sha256::hash({}) == sha256::hash(""));
  CHECK(sha256::hash(none) == sha256::hash(""));
  CHECK(crypto::sha384::hash("abc") == crypto::sha384::hash(bytes));

  using mac = crypto::hmac<sha256>;
  CHECK(mac::mac(bytes, "abc") == mac::mac("abc", bytes));
  CHECK(mac::mac(string, "abc") == mac::mac(bytes, bytes));

  CHECK(crypto::as_text(bytes) == "abc");
  CHECK(crypto::as_text({}).empty());
  // A text with a zero in it is taken whole from a string, up to the zero from an array, and
  // an array without one to its end.
  CHECK(crypto::input(std::string_view("a\0b", 3)).size() == 3);
  CHECK(crypto::input("a\0b").size() == 1);
  struct tag {
    char text[4];
  };
  const auto full = std::make_unique<tag>(tag{{'a', 'b', 'c', 'd'}});
  CHECK(crypto::input(full->text).size() == 4);
  static_assert(!std::is_constructible_v<crypto::input, int>);
  static_assert(!std::is_constructible_v<crypto::input, std::span<const int>>);
}

TEST_CASE("base64url: RFC 4648's texts without their padding, and every character") {
  const auto of = [](const auto&... byte) {
    return std::string(crypto::base64url(std::array{static_cast<std::byte>(byte)...}).view());
  };
  CHECK(crypto::base64url(std::array<std::byte, 0>{}).view().empty());
  CHECK(of('f') == "Zg");
  CHECK(of('f', 'o') == "Zm8");
  CHECK(of('f', 'o', 'o') == "Zm9v");
  CHECK(of('f', 'o', 'o', 'b') == "Zm9vYg");
  CHECK(of('f', 'o', 'o', 'b', 'a') == "Zm9vYmE");
  CHECK(of('f', 'o', 'o', 'b', 'a', 'r') == "Zm9vYmFy");
  const std::string_view digits =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  for (std::size_t value = 0; value < 64; ++value) {
    CHECK(of(value << 2) == std::string{digits[value], 'A'});
    CHECK(of(0, value) == std::string{'A', digits[value >> 4], digits[(value & 15) << 2]});
  }
  static_assert(crypto::base64url(std::array<std::byte, 32>{}).view().size() == 43);
}

TEST_CASE("hex: every byte and every character, both ways") {
  for (int value = 0; value < 256; ++value) {
    const std::array<std::byte, 1> byte{static_cast<std::byte>(value)};
    const auto text = hex(byte);
    const std::string_view digits = "0123456789abcdef";
    CHECK(text.view()[0] == digits[static_cast<std::size_t>(value / 16)]);
    CHECK(text.view()[1] == digits[static_cast<std::size_t>(value % 16)]);
    CHECK(crypto::from_hex<1>(text) == byte);

    // The character with this code, as either digit.
    const char c = static_cast<char>(value);
    const auto low =
        digits.find(static_cast<char>(value >= 'A' && value <= 'F' ? value + 32 : value));
    for (const bool first : {true, false}) {
      const char pair[2] = {first ? c : '7', first ? '7' : c};
      const auto got = crypto::from_hex<1>({pair, 2});
      CHECK(got.has_value() == (low != std::string_view::npos));
      if (got)
        CHECK(std::to_integer<std::size_t>((*got)[0]) == (first ? low * 16 + 7 : 7 * 16 + low));
    }
  }
  CHECK(!crypto::from_hex<2>("abc"));
  CHECK(!crypto::from_hex<2>("abcde"));
  CHECK(!crypto::from_hex<2>(""));
  static_assert(hex(std::array{std::byte{0xa5}}).view() == "a5");
}

TEST_CASE("error: each has a text of its own, and its kind") {
  std::set<std::string_view> texts;
  int count = 0;
  for (const error why :
       {error::entropy_failure, error::request_too_large, error::invalid_public_key,
        error::invalid_private_key, error::zero_shared_secret, error::retries_exhausted,
        error::empty_passphrase, error::cost_too_low, error::not_a_kept_password,
        error::kept_too_costly, error::cost_too_high}) {
    texts.insert(crypto::describe(why));
    ++count;
    const bool source = why == error::entropy_failure || why == error::retries_exhausted;
    const bool data = why == error::not_a_kept_password || why == error::kept_too_costly;
    CHECK(crypto::to_errc(why) == (source ? errc::io_failure
                                   : data ? errc::malformed
                                          : errc::invalid_argument));
    try {
      if (source)
        raise<io_failure>(why);
      if (data)
        raise<malformed_data>(why);
      raise<invalid_argument>(why);
    } catch (const failure& e) {
      CHECK(e.is(why));
      CHECK(std::string_view(e.what()).contains(crypto::describe(why)));
    }
  }
  CHECK(texts.size() == static_cast<std::size_t>(count));
  CHECK(crypto::describe(static_cast<error>(99)) == std::string_view("unknown error"));
}
