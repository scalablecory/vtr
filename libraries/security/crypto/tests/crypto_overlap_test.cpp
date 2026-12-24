// What a cipher does when its result lies on top of something that it still reads: the
// result is right, or the answer is false and no byte has changed.
#include <algorithm>
#include <cstddef>
#include <span>
#include <vector>
#include <vtr/crypto/aes_gcm.hpp>
#include <vtr/crypto/chacha20_poly1305.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

constexpr std::size_t length = 150; // more than two blocks of ChaCha20
constexpr std::size_t sealed_length = length + 16;
constexpr std::byte aad[5] = {std::byte{1}, std::byte{2}, std::byte{3}};
constexpr std::byte nonce_bytes[12] = {std::byte{9}};
constexpr std::span<const std::byte, 12> nonce(nonce_bytes);

template <class A>
A cipher() {
  std::byte key[A::key_size];
  std::ranges::fill(key, std::byte{0x42});
  return A(std::span<const std::byte, A::key_size>(key));
}

std::vector<std::byte> content() {
  std::vector<std::byte> out(length);
  for (std::size_t i = 0; i < length; ++i)
    out[i] = static_cast<std::byte>(i * 7 + 1);
  return out;
}

// Whether two pieces that begin at `a` and `b` may be the input and the result.
bool fits(std::size_t a, std::size_t a_size, std::size_t b, std::size_t b_size) {
  return a == b || a + a_size <= b || b + b_size <= a;
}

// Runs `f` for the input at a fixed place and the result at every place around it.
template <class A>
void seal_at_every_offset() {
  const A a = cipher<A>();
  const auto plain = content();
  std::vector<std::byte> right(sealed_length);
  REQUIRE(a.seal(nonce, aad, plain, right));

  constexpr std::size_t at = sealed_length;
  std::size_t taken = 0, refused = 0;
  for (std::size_t to = 0; to <= at + length; ++to) {
    std::vector<std::byte> room(at + length + sealed_length, std::byte{0xee});
    std::ranges::copy(plain, room.begin() + at);
    const auto before = room;
    const auto out = std::span(room).subspan(to, sealed_length);
    const bool answer = a.seal(nonce, aad, std::span(room).subspan(at, length), out);
    REQUIRE(answer == fits(at, length, to, sealed_length));
    if (answer)
      REQUIRE(std::ranges::equal(out, right));
    else
      REQUIRE(room == before);
    ++(answer ? taken : refused);
  }
  CHECK_EQ(taken, 3u); // just before, together, just behind
  CHECK_EQ(refused, at + length - 2);
}

template <class A>
void open_at_every_offset() {
  const A a = cipher<A>();
  const auto plain = content();
  std::vector<std::byte> sealed(sealed_length);
  REQUIRE(a.seal(nonce, aad, plain, sealed));

  constexpr std::size_t at = length;
  std::size_t taken = 0, refused = 0;
  for (std::size_t to = 0; to <= at + sealed_length; ++to) {
    std::vector<std::byte> room(at + sealed_length + length, std::byte{0xee});
    std::ranges::copy(sealed, room.begin() + at);
    const auto before = room;
    const auto out = std::span(room).subspan(to, length);
    const bool answer = a.open(nonce, aad, std::span(room).subspan(at, sealed_length), out);
    REQUIRE(answer == fits(at, sealed_length, to, length));
    if (answer)
      REQUIRE(std::ranges::equal(out, plain));
    else
      REQUIRE(room == before);
    ++(answer ? taken : refused);
  }
  CHECK_EQ(taken, 3u);
  CHECK_EQ(refused, at + sealed_length - 2);
}

// The result over the associated data or over the nonce, which are read again after the
// content has been locked. The 32 bytes hold the two at the given places: a result that covers
// the first covers the second too, so each has to come last once.
template <class A>
void result_over_the_rest(std::size_t nonce_at, std::size_t name_at) {
  const A a = cipher<A>();
  const auto plain = content();
  for (std::size_t to = 0; to <= 40; ++to) {
    std::vector<std::byte> room(40 + sealed_length, std::byte{0xee});
    const auto out = std::span(room).subspan(to, sealed_length);
    const auto name = std::span(room).subspan(name_at, 20);
    const std::span<const std::byte, 12> once(room.data() + nonce_at, 12);
    const auto before = room;
    std::vector<std::byte> right(sealed_length);
    REQUIRE(a.seal(once, name, plain, right));
    const bool answer = a.seal(once, name, plain, out);
    REQUIRE(answer == (to >= 32));
    if (answer)
      REQUIRE(std::ranges::equal(out, right));
    else
      REQUIRE(room == before);
  }
}

} // namespace

TEST_CASE("crypto: seal gives the right box or false, wherever the result lies") {
  seal_at_every_offset<crypto::chacha20_poly1305>();
  seal_at_every_offset<crypto::aes128_gcm>();
  seal_at_every_offset<crypto::aes256_gcm>();
}

TEST_CASE("crypto: open gives the right content or false, wherever the result lies") {
  open_at_every_offset<crypto::chacha20_poly1305>();
  open_at_every_offset<crypto::aes128_gcm>();
  open_at_every_offset<crypto::aes256_gcm>();
}

TEST_CASE("crypto: seal does not write over the nonce or the associated data") {
  result_over_the_rest<crypto::chacha20_poly1305>(0, 12);
  result_over_the_rest<crypto::chacha20_poly1305>(20, 0);
  result_over_the_rest<crypto::aes128_gcm>(0, 12);
  result_over_the_rest<crypto::aes128_gcm>(20, 0);
}

TEST_CASE("crypto: content of no bytes may lie anywhere") {
  const auto a = cipher<crypto::chacha20_poly1305>();
  std::vector<std::byte> room(16);
  CHECK(a.seal(nonce, aad, std::span(room).subspan(5, 0), room));
  std::vector<std::byte> right(16);
  REQUIRE(a.seal(nonce, aad, {}, right));
  CHECK(room == right);
  CHECK(a.open(nonce, aad, room, std::span(room).subspan(5, 0)));
  CHECK(room == right);
}
