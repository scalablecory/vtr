// What a program pays once when it starts: Windows' list of authorities, read and parsed.
#include <vtr/bench/bench.hpp>
#include <vtr/x509/system_anchors.hpp>

BENCHMARK("x509-windows: read this Windows' authorities (once per process)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(vtr::x509::system_anchors());
}

VTR_BENCH_MAIN
