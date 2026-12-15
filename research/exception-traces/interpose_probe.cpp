// Probe: does a `__cxa_throw` defined in the executable see libstdc++.so's own throws?
//
// The alternative to `--wrap=__cxa_throw` plus `-static-libstdc++` (decision 0105 item 5):
// ELF symbol interposition. The executable defines `__cxa_throw`, counts, and calls the
// shared library's definition found with dlsym(RTLD_NEXT). The question is whether
// libstdc++.so reaches its own `__cxa_throw` through the PLT (then the executable's
// definition interposes on it) or binds it inside the library (-Bsymbolic, protected or
// hidden visibility: then only the program's own throws are seen).
//
//   g++-14 -std=c++23 -O2 interpose_probe.cpp -o interpose -ldl && ./interpose
//   clang++-20 (same)
// It prints how many throws the hook saw for a program `throw` and for `vector::at`.
#include <cstdio>
#include <dlfcn.h>
#include <stdexcept>
#include <typeinfo>
#include <vector>

namespace {
int seen = 0;
using throw_fn = void (*)(void*, void*, void (*)(void*));
} // namespace

// The type is `void*`, as GCC declares its builtin (the ABI's is `std::type_info*`).
extern "C" [[noreturn]] void __cxa_throw(void* object, void* type, void (*destroy)(void*)) {
  ++seen;
  static throw_fn real = reinterpret_cast<throw_fn>(dlsym(RTLD_NEXT, "__cxa_throw"));
  real(object, type, destroy);
  __builtin_unreachable();
}

[[gnu::noinline]] void own_throw() { throw std::runtime_error("own"); }

int main() {
  try {
    own_throw();
  } catch (const std::exception&) {
  }
  std::printf("program throw: hook saw %d\n", seen);
  seen = 0;
  try {
    std::vector<int> v;
    (void)v.at(1); // libstdc++.so's __throw_out_of_range_fmt, inside the library
  } catch (const std::out_of_range&) {
  }
  std::printf("libstdc++.so throw (vector::at): hook saw %d\n", seen);
}
