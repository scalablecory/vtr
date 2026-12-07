// QEMU test: the bare-metal entropy source passes the shared entropy contract (the same
// suite as getrandom and the simulator's seeded source).
#include <vtr/platform/platform.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/random/testing/entropy_contract.hpp>

int vtr::platform::app_main() noexcept {
  platform::cpu_entropy e;
  platform::print("rdseed %d rdrand %d\n", platform::x86_rng::has_seed() ? 1 : 0,
                  platform::x86_rng::has_rand() ? 1 : 0);
  const char* r = random::testing::entropy_contract(e);
  if (r) {
    platform::print("entropy contract FAILED: %s\n", r);
    return 1;
  }
  random::generator g(random::key{0, 0});
  if (!random::seed_from(e, g))
    return 1;
  const auto& s = e.stats();
  platform::print("entropy contract ok (rdseed words %llu, rdrand words %llu, retries %llu, "
                  "health failures %llu)\n",
                  static_cast<unsigned long long>(s.seed_words),
                  static_cast<unsigned long long>(s.rand_words),
                  static_cast<unsigned long long>(s.retries),
                  static_cast<unsigned long long>(s.health_failures));
  return 0;
}
