// What a composition pays once at start: a root generator keyed from the system's, from which
// every secret and seed then comes (random-linux's benchmark, for Windows).
#include <vtr/bench/bench.hpp>
#include <vtr/random/bcrypt.hpp>
#include <vtr/random/generator.hpp>

BENCHMARK("random-windows: key a generator from BCryptGenRandom (once per process)", n) {
  vtr::random::bcrypt_source source;
  vtr::random::generator root(vtr::random::key{0, 0});
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(vtr::random::seed_from(source, root));
    vtr::bench::do_not_optimize(root);
  }
}

VTR_BENCH_MAIN
