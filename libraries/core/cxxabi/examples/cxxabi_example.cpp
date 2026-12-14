// cxxabi: how the personality routine reads a function's exception table. Builds the
// LSDA a compiler emits for
//
//   void f() {
//     guard g;                       // a cleanup around both calls
//     try { call(); }                // call site 1
//     catch (const error&) { ... }   // type 1
//     catch (...) { ... }            // type 2 (0: catch-all)
//     call();                        // call site 2: only the cleanup
//   }
//
// and prints what the personality decides at each call for a thrown `error`, for another
// type, for a foreign exception and in a forced unwind, then at a pc no call site covers
// (code the compiler marked as never throwing: the exception must terminate).
#include <cstdint>
#include <cstdio>

#include <vtr/cxxabi/personality.hpp>
#include <vtr/cxxabi/testing/lsda_builder.hpp>

using namespace vtr::cxxabi;

namespace {

using word = std::uint64_t;
constexpr word table_at = 0x50000;
constexpr word function = 0x401000;
constexpr word error_type = 0x60010; // the address of `error`'s type-info

struct thrown {
  word type;
  bool is_native;
  [[nodiscard]] bool native() const { return is_native; }
  bool catches(word clause) { return clause == type; }
};

const char* name(found what) {
  switch (what) {
  case found::nothing:
    return "nothing";
  case found::cleanup:
    return "cleanup";
  case found::handler:
    return "handler";
  case found::terminate:
    return "terminate";
  }
  return "?";
}

} // namespace

int main() {
  const auto bytes = testing::build_lsda<word>(
      testing::lsda_spec{
          .sites = {{.start = 0x10, .length = 0x5, .landing_pad = 0x40, .chain = 0},
                    {.start = 0x20, .length = 0x5, .landing_pad = 0x60, .chain = -1}},
          .chains = {{1, 2, 0}},
          .types = {error_type, 0},
          .specs = {}},
      table_at);
  const vtr::unwind::section<word> table{bytes, table_at};
  const vtr::unwind::bounded_memory<word> memory{};
  struct scenario {
    const char* what;
    thrown exception;
    bool catches;
  };
  const scenario scenarios[] = {{"an error", {error_type, true}, true},
                                {"another type", {0x60020, true}, true},
                                {"a foreign exception", {0, false}, true},
                                {"a forced unwind", {0, false}, false}};
  for (const word call : {word{0x14}, word{0x24}, word{0x30}}) {
    for (const auto& s : scenarios) {
      thrown m = s.exception;
      const auto d = decide(table, table_at, function, function + call, s.catches, m, memory);
      if (!d) {
        return 1;
      }
      std::printf("call at +0x%02llx, %-19s: %-9s", static_cast<unsigned long long>(call), s.what,
                  name(d->what));
      if (d->what == found::handler || d->what == found::cleanup) {
        std::printf(" pad +0x%02llx selector %lld",
                    static_cast<unsigned long long>(d->landing_pad - function),
                    static_cast<long long>(d->switch_value));
      }
      std::printf("\n");
    }
  }
  return 0;
}
