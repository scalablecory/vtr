#include <cstdint>
#include <vtr/random/bcrypt.hpp>
#include <vtr/random/predictable.hpp>
#include <vtr/random/system.hpp>
#include <vtr/random/testing/entropy_contract.hpp>
#include <vtr/testing/testing.hpp>

using vtr::random::bcrypt_source;
using vtr::random::detail::next_request;

TEST_CASE("random-windows: BCryptGenRandom passes the entropy contract") {
  bcrypt_source source;
  const char* const broken = vtr::random::testing::entropy_contract(source);
  CHECK(broken == nullptr);
}

TEST_CASE("random-windows: system_source passes the entropy contract, and is not predictable") {
  vtr::random::system_source source;
  CHECK(vtr::random::testing::entropy_contract(source) == nullptr);
  CHECK(!vtr::random::predictable_source<vtr::random::system_source>);
}

TEST_CASE("random-windows: no bytes at no address are filled") {
  bcrypt_source source;
  CHECK(source.fill({}));
}

TEST_CASE("random-windows: what Windows refuses is a failure") {
  bcrypt_source source;
  CHECK(!source.fill(std::span<std::byte>(static_cast<std::byte*>(nullptr), 16)));
}

TEST_CASE("random-windows: a request over 4 GiB is asked for in parts that fit 32 bits") {
  constexpr std::size_t limit = std::size_t{1} << 32;
  for (const std::size_t size :
       {std::size_t{1}, limit - 1, limit, limit + 1, 2 * limit, 3 * limit + 5}) {
    std::size_t left = size;
    int calls = 0;
    while (left != 0 && calls < 100) {
      const std::size_t part = next_request(left);
      REQUIRE(part != 0);
      REQUIRE(part <= left);
      CHECK_EQ(static_cast<std::uint32_t>(part), part);
      left -= part;
      ++calls;
    }
    CHECK_EQ(left, std::size_t{0});
  }
}
