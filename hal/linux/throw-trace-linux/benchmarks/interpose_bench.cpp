// What the capture costs a throw from inside libstdc++.so (`vector::at`'s out_of_range),
// interposed and traced, and what a lookup of the runtime's definition costs (once per
// program per function).
#include <cstdint>
#include <stdexcept>
#include <vector>

#include <vtr/bench/bench.hpp>
#include <vtr/throw_trace/linux.hpp>

namespace {

[[gnu::noinline]] int call_at(const std::vector<int>& v) { return v.at(1); }
int (*volatile call_at_fn)(const std::vector<int>&) = call_at;

} // namespace

BENCHMARK("throw-trace-linux: vector::at's throw and catch, interposed and traced", n) {
  const std::vector<int> empty;
  for (std::uint64_t i = 0; i < n; ++i) {
    try {
      vtr::bench::do_not_optimize(call_at_fn(empty));
    } catch (const std::out_of_range& e) {
      vtr::bench::do_not_optimize(e);
    }
  }
}

BENCHMARK("throw-trace-linux: next_definition of __cxa_throw", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    void* found = vtr::throw_trace::linux_runtime::next_definition("__cxa_throw", nullptr);
    vtr::bench::do_not_optimize(found);
  }
}

VTR_BENCH_MAIN
