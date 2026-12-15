// Symbols for a host that runs as a Linux process (the Linux host and the simulated one):
// a web::symbol_source that names a return address by the dynamic symbol table
// (dladdr(3)) and demangles it (the C++ ABI's __cxa_demangle), so web's error page shows a
// trace as function names and offsets (decision 0105). The process must export its
// symbols (-rdynamic, CMake's ENABLE_EXPORTS, which vtr_app sets): without that dladdr
// knows only the shared libraries' functions, and a frame of the program's own shows as
// its address alone. A function with internal linkage is never exported, so it is never
// named. Inline functions here are emitted only by a program that names its error page.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cxxabi.h>
#include <dlfcn.h>
#include <span>
#include <string_view>

namespace vtr::web_host {

// The Linux and simulated hosts' symbol_source (web::error_page's Symbols there).
struct hosted_symbols {
  // The function holding the return address `pc`, demangled into `out` (cut to its size),
  // and pc's offset in it; empty when no exported symbol holds it. A name the demangler
  // refuses is copied as it is (Clang 20's `Tk` constrained-parameter mangling, which GCC
  // 14's libstdc++ does not know: `vtr::raise<K>` built by Clang shows mangled).
  static std::string_view function_at(std::uintptr_t pc, std::span<char> out,
                                      std::uintptr_t& out_offset) noexcept {
    Dl_info info{};
    // pc - 1: a return address may be the first byte of the next function.
    if (dladdr(reinterpret_cast<void*>(pc - 1), &info) == 0 || info.dli_sname == nullptr)
      return {};
    out_offset = pc - reinterpret_cast<std::uintptr_t>(info.dli_saddr);
    return demangled(info.dli_sname, out);
  }
  // The demangled type name (std::type_info::name's mangled form), or `mangled` as is.
  static std::string_view type_name(const char* mangled, std::span<char> out) noexcept {
    return demangled(mangled, out);
  }

private:
  // __cxa_demangle allocates its answer with malloc; it is copied into `out` and freed.
  static std::string_view demangled(const char* name, std::span<char> out) noexcept {
    int status = 0;
    char* readable = abi::__cxa_demangle(name, nullptr, nullptr, &status);
    const char* from = status == 0 && readable != nullptr ? readable : name;
    const std::size_t size = std::min(std::strlen(from), out.size());
    std::memcpy(out.data(), from, size);
    std::free(readable);
    return {out.data(), size};
  }
};

} // namespace vtr::web_host
