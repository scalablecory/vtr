#include <vtr/random/getrandom.hpp>
#include <vtr/random/testing/entropy_contract.hpp>
#include <vtr/testing/testing.hpp>

TEST_CASE("random-linux: getrandom passes the entropy contract") {
  vtr::random::getrandom_source s;
  const char* r = vtr::random::testing::entropy_contract(s);
  CHECK(r == nullptr);
}

TEST_CASE("random-linux: large requests are filled completely") {
  vtr::random::getrandom_source s;
  static std::byte big[1 << 20];
  CHECK(s.fill(big));
  std::size_t zeros = 0;
  for (std::byte b : big)
    zeros += b == std::byte{0} ? 1 : 0;
  CHECK(zeros < 5000); // expected 4096
}
