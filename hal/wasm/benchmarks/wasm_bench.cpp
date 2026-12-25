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

BENCHMARK("wasm: 64 bytes received and answered", n) {
  static vtr::wasm::text_buffer<128> shared;
  unsigned length = 64;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(shared);
    length = shared.answer(shared.received(length));
  }
  vtr::bench::do_not_optimize(length);
}

VTR_BENCH_MAIN
