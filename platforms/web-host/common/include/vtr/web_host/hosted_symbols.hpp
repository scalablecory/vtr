// Symbols for a host that runs as a Linux process (the Linux host and the simulated one):
// a web::symbol_source that names a return address and classes its frame, so web's error
// page shows a trace as function names and offsets (decisions 0105 and 0107 item 10).
//
// Two sources, in order:
// - The name table appended to the program's own file (`TRACE_NAMES` for a hosted build:
//   vtr_app's TRACES, or vtr_trace_names on a test binary, runs trace_names.py --append
//   after the link; throw-trace-linux's vtr/throw_trace/appended.hpp reads it). It names
//   every function of the executable, a coroutine's resume and destroy functions too
//   (which have internal linkage), by the image's short names (`take(...)`,
//   `vtr::raise<...>(...)`), and classes each as the application's or the platform's. It
//   is read from /proc/self/exe at the first lookup and kept mapped.
// - The dynamic symbol table (dladdr(3)), demangled (the C++ ABI's __cxa_demangle), for a
//   frame the table does not hold (the shared libraries': libstdc++.so's), or every frame
//   when the file has no table. `strip` or `objcopy` on the executable drops the appended
//   table, so a stripped program names by this alone. The program must export its symbols
//   (-rdynamic, CMake's ENABLE_EXPORTS, which vtr_app sets): without that dladdr knows only
//   the shared libraries' functions. A function with internal linkage is never exported,
//   so it is never named this way.
// Inline functions here are emitted only by a program that names its error page.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cxxabi.h>
#include <dlfcn.h>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/throw_trace/appended.hpp>
#include <vtr/throw_trace/lines.hpp>
#include <vtr/throw_trace/names.hpp>
#include <vtr/web/errors.hpp>

// The ELF header's address, where the program's first loaded byte is (both GNU ld and lld
// define it for a program that refers to it): the base of the appended table's offsets.
// NOLINTNEXTLINE(readability-identifier-naming,bugprone-reserved-identifier): the linker's
extern "C" const char __ehdr_start[];

namespace vtr::web_host {

// The Linux and simulated hosts' symbol_source (web::error_page's Symbols there).
struct hosted_symbols {
  // The function holding the return address `pc`, its name into `out` (cut to its size),
  // and pc's offset in it; empty when neither the table nor an exported symbol holds it.
  // A name the demangler refuses is copied as it is (Clang 20's `Tk` constrained-parameter
  // mangling, which GCC 14's libstdc++ does not know).
  static std::string_view function_at(std::uintptr_t pc, std::span<char> out,
                                      std::uintptr_t& out_offset) noexcept {
    // pc - 1: a return address may be the first byte of the next function.
    if (const auto* table = names(); table != nullptr && in_program(pc)) {
      std::uint32_t into = 0;
      const std::string_view name = table->function_at(offset_of(pc) - 1, out, into);
      if (!name.empty()) {
        out_offset = std::uintptr_t{into} + 1;
        return name;
      }
    }
    Dl_info info{};
    if (dladdr(reinterpret_cast<void*>(pc - 1), &info) == 0 || info.dli_sname == nullptr)
      return {};
    out_offset = pc - reinterpret_cast<std::uintptr_t>(info.dli_saddr);
    return demangled(info.dli_sname, out);
  }
  // Whose code the frame at return address `pc` is, by the appended table's classes:
  // unclassed when the program has no table or an unclassed one, the platform's for a pc
  // outside the program or that no function of it holds.
  static web::frame_origin origin_at(std::uintptr_t pc) noexcept {
    const auto* table = names();
    if (table == nullptr || !table->classed())
      return web::frame_origin::unclassed;
    if (!in_program(pc))
      return web::frame_origin::platform;
    return table->application_at(offset_of(pc) - 1) ? web::frame_origin::application
                                                    : web::frame_origin::platform;
  }
  // From the line table behind the names, which has the calls of the application's functions:
  // the name of the application's function inlined at the call that returns to `pc`, the
  // innermost at `level` 0; empty past the last.
  static std::string_view inlined_at(std::uintptr_t pc, std::uint32_t level,
                                     std::span<char> out) noexcept {
    const auto& lines = appended().lines();
    return lines && in_program(pc) ? lines->inlined_at(offset_of(pc), level, out)
                                   : std::string_view();
  }
  // The file and line of the call in the function at `level` ("hello.cpp:104"), into `out`, the
  // one that holds the call being behind the inlined ones; empty for a call the table lacks.
  static std::string_view place_at(std::uintptr_t pc, std::uint32_t level,
                                   std::span<char> out) noexcept {
    const auto& lines = appended().lines();
    return lines && in_program(pc) ? lines->place_at(offset_of(pc), level, out)
                                   : std::string_view();
  }
  // The text of that line, in the table read. trace_names.py writes the lines into the table
  // when the program has this function, which it knows by its name: change both.
  static std::string_view source_at(std::uintptr_t pc, std::uint32_t level) noexcept {
    const auto& lines = appended().lines();
    return lines && in_program(pc) ? lines->source_at(offset_of(pc), level) : std::string_view();
  }
  // The demangled type name (std::type_info::name's mangled form), or `mangled` as is.
  static std::string_view type_name(const char* mangled, std::span<char> out) noexcept {
    return demangled(mangled, out);
  }

private:
  // The program's appended tables: read once, at the first call.
  static const throw_trace::linux_runtime::appended_names& appended() noexcept {
    static const throw_trace::linux_runtime::appended_names tables("/proc/self/exe");
    return tables;
  }
  // The table of names, or null.
  static const throw_trace::name_table* names() noexcept {
    return appended().table() ? &*appended().table() : nullptr;
  }
  // Whether `pc - 1` lies in the table's reach: past the program's first byte, within 4 GiB.
  static bool in_program(std::uintptr_t pc) noexcept {
    const auto base = reinterpret_cast<std::uintptr_t>(__ehdr_start);
    return pc > base && pc - base <= 0xffffffffU;
  }
  static std::uint32_t offset_of(std::uintptr_t pc) noexcept {
    return static_cast<std::uint32_t>(pc - reinterpret_cast<std::uintptr_t>(__ehdr_start));
  }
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
