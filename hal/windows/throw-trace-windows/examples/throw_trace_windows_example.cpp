// throw-trace-windows: a throw from inside Microsoft's C++ library (`vector::at`), held,
// thrown again and caught, with the trace of where it was first thrown. The addresses are
// those of the program's file, which `llvm-symbolizer --obj=PROGRAM.exe` names from the PDB
// beside it.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <exception>
#include <stdexcept>
#include <vector>
#include <vtr/throw_trace/trace.hpp>
#include <vtr/throw_trace/windows.hpp>

namespace {

// How far the program was loaded from the address its file names.
std::uintptr_t load_offset() {
  const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
  const auto* const dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
  const auto* const headers = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
  return base - headers->OptionalHeader.ImageBase;
}

std::exception_ptr failure_of_at() {
  const std::vector<int> empty;
  try {
    std::printf("%d\n", empty.at(1));
  } catch (const std::out_of_range&) {
    return std::current_exception();
  }
  return nullptr;
}

} // namespace

int main() {
  const std::exception_ptr held = failure_of_at();
  try {
    std::rethrow_exception(held);
  } catch (const std::exception& e) {
    const auto trace = vtr::throw_trace::find(e);
    if (!trace)
      return 1;
    std::printf("%s: %u frames, %zu records in use\n", e.what(), trace->count,
                vtr::throw_trace::windows_runtime::records_in_use());
    for (std::uint8_t i = 0; i < trace->count; ++i)
      std::printf("  #%u 0x%zx\n", i, static_cast<std::size_t>(trace->frames[i] - load_offset()));
  }
  return vtr::throw_trace::windows_runtime::records_in_use() == 1 ? 0 : 1; // `held`'s
}
