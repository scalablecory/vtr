// What a throw pays in the C++ runtime per frame and per exception: the personality's
// decision for a frame (the LSDA header, the call-site search through a function's
// table, the action chain and the type match), and the per-core state's allocate, throw,
// catch and end of one exception.
#include <cstdint>
#include <vector>

#include <vtr/bench/bench.hpp>
#include <vtr/cxxabi/personality.hpp>
#include <vtr/cxxabi/runtime.hpp>
#include <vtr/cxxabi/testing/lsda_builder.hpp>

using namespace vtr::cxxabi;
using vtr::cxxabi::testing::build_lsda;
using vtr::cxxabi::testing::call_site_spec;
using vtr::cxxabi::testing::lsda_spec;

namespace {

using word = std::uint64_t;
constexpr word table_at = 0x50000;
constexpr word fn = 0x401000;
constexpr std::size_t sites = 32; // a large function's call sites

// A function with `sites` call sites, each with a chain of two typed clauses and
// catch (...), the last clause catching.
std::vector<std::byte> table() {
  lsda_spec spec{.sites = {}, .chains = {{1, 2, 3}}, .types = {0xa000, 0xb000, 0}, .specs = {}};
  for (std::size_t i = 0; i < sites; ++i) {
    spec.sites.push_back(call_site_spec{
        .start = 0x10 * i, .length = 0x10, .landing_pad = 0x1000 + 0x10 * i, .chain = 0});
  }
  return build_lsda<word>(spec, table_at);
}

struct no_match {
  [[nodiscard]] bool native() const { return true; }
  bool catches(word /*type*/) { return false; }
};

} // namespace

BENCHMARK("cxxabi: the personality's decision at the last of 32 call sites", n) {
  const auto bytes = table();
  const vtr::unwind::section<word> sec{bytes, table_at};
  const vtr::unwind::bounded_memory<word> memory{};
  no_match m;
  for (std::uint64_t i = 0; i < n; ++i) {
    auto d = decide(sec, table_at, fn, fn + 0x10 * (sites - 1) + 4, true, m, memory);
    vtr::bench::do_not_optimize(d);
  }
}

BENCHMARK("cxxabi: allocate, throw, catch and end one exception", n) {
  core_state state;
  int type = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    void* object = allocate_exception(state, 16);
    auto* header = prepare_throw(state, object, &type, nullptr, nullptr);
    vtr::bench::do_not_optimize(begin_catch(state, header));
    end_catch(state);
  }
}

VTR_BENCH_MAIN
