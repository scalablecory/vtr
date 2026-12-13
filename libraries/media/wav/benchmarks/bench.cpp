#include <array>
#include <vtr/bench/bench.hpp>
#include <vtr/wav/wav.hpp>
BENCHMARK("wav: representative operation", n) {
  std::array<std::byte, 80> bytes{};
  auto size = vtr::wav::write_header({vtr::wav::format::pcm_s16, 2, 48000}, 100, bytes);
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::wav::reader r;
    auto result = r.feed(std::span(bytes).first(*size));
    vtr::bench::do_not_optimize(result);
  }
}
VTR_BENCH_MAIN
