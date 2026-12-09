// Seeds a generator from the CPU's entropy instructions, as the UEFI image does at boot,
// in an ordinary process (RDSEED and RDRAND are unprivileged).
#include <cstdio>
#include <vtr/random/generator.hpp>
#include <vtr/x86_64/x86_64.hpp>

int main() {
  using vtr::x86_64::x86_rng;
  std::printf("rdseed %s, rdrand %s\n", x86_rng::has_seed() ? "yes" : "no",
              x86_rng::has_rand() ? "yes" : "no");
  vtr::x86_64::cpu_entropy e;
  vtr::random::generator g(vtr::random::key{0, 0});
  if (!vtr::random::seed_from(e, g)) {
    std::printf("no usable entropy instruction\n");
    return 0; // not an error on such a CPU: the image would refuse to start
  }
  const auto& s = e.stats();
  std::printf(
      "seeded: %llu rdseed words, %llu rdrand words, %llu retries; first draw %llu\n",
      static_cast<unsigned long long>(s.seed_words), static_cast<unsigned long long>(s.rand_words),
      static_cast<unsigned long long>(s.retries), static_cast<unsigned long long>(g.below(1000)));
  return 0;
}
