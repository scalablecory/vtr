// The harness of a benchmark that is a WebAssembly module (vtr_browser_benchmark in
// cmake/vtr-wasm.cmake). A module has no clock: tools/bench/page/bench.html asks for the names,
// times each function, and says the result as the program of bench.hpp does, which includes this on
// wasm32.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/bench/measured.hpp>

namespace vtr::bench {

// The benchmarks of the module, in the order of its source. More than it has room for stop it.
class entries {
public:
  void push_back(const entry& each) noexcept {
    if (count_ == sizeof each_ / sizeof each_[0])
      __builtin_trap();
    each_[count_++] = each;
  }
  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  // Past the last it is one without a name that does nothing.
  [[nodiscard]] entry at(unsigned index) const noexcept {
    return index < count_ ? each_[index] : entry{"", [](std::uint64_t) {}};
  }

private:
  entry each_[64]{};
  std::size_t count_ = 0;
};
inline entries& registry() {
  static constinit entries all;
  return all;
}

} // namespace vtr::bench

#define VTR_BENCH_EXPORT(name) extern "C" [[clang::export_name(#name)]]
#define VTR_BENCH_MAIN                                                                             \
  VTR_BENCH_EXPORT(bench_count) unsigned bench_count() {                                           \
    return static_cast<unsigned>(::vtr::bench::registry().size());                                 \
  }                                                                                                \
  VTR_BENCH_EXPORT(bench_name) const char* bench_name(unsigned i) {                                \
    return ::vtr::bench::registry().at(i).name.data();                                             \
  }                                                                                                \
  VTR_BENCH_EXPORT(bench_name_length) unsigned bench_name_length(unsigned i) {                     \
    return static_cast<unsigned>(::vtr::bench::registry().at(i).name.size());                      \
  }                                                                                                \
  VTR_BENCH_EXPORT(bench_smoke) void bench_smoke() { ::vtr::bench::smoke_flag() = true; }          \
  VTR_BENCH_EXPORT(bench_run) void bench_run(unsigned i, double iterations) {                      \
    ::vtr::bench::registry().at(i).fn(static_cast<std::uint64_t>(iterations));                     \
  }
