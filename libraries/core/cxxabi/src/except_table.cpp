// The section holding the image's LSDAs, through its linker script's symbols (abi.hpp):
// .gcc_except_table on the DWARF targets, .ARM.extab on 32-bit Arm.
#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/cxxabi/abi.hpp>

extern "C" {
// Defined by the linker script around the section. Hidden: a static PIE resolves them
// pc-relative, so the addresses are the loaded ones.
#if defined(VTR_UNWIND_EHABI)
[[gnu::visibility("hidden")]] extern const std::byte __extab_start[];
[[gnu::visibility("hidden")]] extern const std::byte __extab_end[];
#else
[[gnu::visibility("hidden")]] extern const std::byte __gcc_except_table_start[];
[[gnu::visibility("hidden")]] extern const std::byte __gcc_except_table_end[];
#endif
}

namespace vtr::cxxabi {

unwind::section<unwind::native_arch::word> except_table() noexcept {
  using word = unwind::native_arch::word;
#if defined(VTR_UNWIND_EHABI)
  const std::byte* begin = __extab_start;
  const std::byte* end = __extab_end;
#else
  const std::byte* begin = __gcc_except_table_start;
  const std::byte* end = __gcc_except_table_end;
#endif
  return {std::span<const std::byte>(begin, static_cast<std::size_t>(end - begin)),
          static_cast<word>(reinterpret_cast<std::uintptr_t>(begin))};
}

} // namespace vtr::cxxabi
