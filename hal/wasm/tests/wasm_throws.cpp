// A module that must not link, with the linker's message saying why: it throws
// (wasm_throws_refused), or with VTR_CATCHES it only catches (wasm_catches_refused).
#include <vtr/core/failure.hpp>
#include <vtr/wasm/module.hpp>

#ifdef VTR_CATCHES
[[clang::import_name("outside")]] void outside();

VTR_WASM_EXPORT(ask) int ask(int value) {
  try {
    outside();
  } catch (...) {
    return 1;
  }
  return value;
}
#else
VTR_WASM_EXPORT(ask) int ask(int value) {
  if (value == 0)
    vtr::raise<vtr::state_conflict>(vtr::errc::closed);
  return value;
}
#endif
