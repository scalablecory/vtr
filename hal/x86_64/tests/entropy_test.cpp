// The bare-metal entropy source on this host's CPU: RDSEED and RDRAND are unprivileged, so
// the same instructions the UEFI image uses pass the shared entropy contract here too
// (entropy_contract_qemu runs it in the guest).
#include <cstdio>
#include <vtr/random/testing/entropy_contract.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/x86_64/x86_64.hpp>

using namespace vtr;

TEST_CASE("x86_64: the CPU entropy source passes the entropy contract") {
  if (!x86_64::x86_rng::has_seed() && !x86_64::x86_rng::has_rand()) {
    std::printf("skipped: this CPU has neither RDSEED nor RDRAND\n");
    return;
  }
  x86_64::cpu_entropy e;
  const char* failure = random::testing::entropy_contract(e);
  CHECK(failure == nullptr);
  if (failure)
    std::printf("contract: %s\n", failure);
  const auto& s = e.stats();
  CHECK(s.seed_words + s.rand_words > 0);
  CHECK_EQ(s.health_failures, 0u);
}

TEST_CASE("x86_64: RDRAND words differ from one another") {
  if (!x86_64::x86_rng::has_rand())
    return;
  std::uint64_t a = 0, b = 0;
  REQUIRE(x86_64::x86_rng::rand(a));
  REQUIRE(x86_64::x86_rng::rand(b));
  CHECK(a != b);
}
