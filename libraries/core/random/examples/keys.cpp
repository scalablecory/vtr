// Standalone example: key a generator and a SipHash secret from an entropy source, the way a
// composition root does at start-up. Uses the deterministic source so it runs anywhere; a
// real composition passes random::getrandom_source (Linux) or platform::cpu_entropy.
#include <cstdio>
#include <vtr/random/generator.hpp>

int main() {
  vtr::random::seeded_source entropy(2026);
  vtr::random::generator rng(vtr::random::key{0, 0});
  vtr::random::key isn_key{0, 0};
  if (!vtr::random::seed_from(entropy, rng) || !vtr::random::make_key(entropy, isn_key))
    return 1;
  std::printf("xid %08x, jitter %lld ms, tuple hash %016llx\n", rng.next32(),
              static_cast<long long>(rng.between(-1000, 1000)),
              static_cast<unsigned long long>(
                  vtr::random::siphash24_words(isn_key, {0xc0a80001c0a80002ull, 0x50c350ull})));
  return 0;
}
