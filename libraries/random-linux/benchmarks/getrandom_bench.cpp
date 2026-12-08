// What callers pay for: a Linux composition keys its root generator from getrandom(2) once
// at start (examples/web-app/linux_common.hpp root_rng), then derives every secret and
// seed from the generator (whose cost is the random library's benchmark).
#include <vtr/bench/bench.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/random/getrandom.hpp>

BENCHMARK("random-linux: key a generator from getrandom (once per process)", n) {
  vtr::random::getrandom_source s;
  vtr::random::generator g(vtr::random::key{0, 0});
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(vtr::random::seed_from(s, g));
    vtr::bench::do_not_optimize(g);
  }
}

VTR_BENCH_MAIN
