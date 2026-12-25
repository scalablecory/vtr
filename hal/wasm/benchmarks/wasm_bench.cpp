// The layer's own work, on a host: the product that the runtime computes for the compiler, and
// a text through the buffer.
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/wasm/detail/multiply.hpp>
#include <vtr/wasm/module.hpp>

BENCHMARK("wasm: product of two 128-bit numbers", n) {
  vtr::wasm::detail::two_words now{0x9e3779b97f4a7c15, 1};
  for (std::uint64_t i = 0; i < n; ++i)
    now = vtr::wasm::detail::multiply(now, {0xbf58476d1ce4e5b9, i});
  vtr::bench::do_not_optimize(now.high);
}

// Not the text itself: moved onto its own place it costs nothing.
BENCHMARK("wasm: 65 bytes received, all but the first answered", n) {
  static vtr::wasm::text_buffer<128> shared;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(shared);
    vtr::bench::do_not_optimize(shared.answer(shared.received(65).substr(1)));
  }
}

VTR_BENCH_MAIN
