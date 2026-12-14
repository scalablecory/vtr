// The image's .gcc_except_table through its linker script's symbols (abi.hpp).
#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/cxxabi/abi.hpp>

extern "C" {
// Defined by the linker script around .gcc_except_table. Hidden: a static PIE resolves
// them pc-relative, so the addresses are the loaded ones.
[[gnu::visibility("hidden")]] extern const std::byte __gcc_except_table_start[];
[[gnu::visibility("hidden")]] extern const std::byte __gcc_except_table_end[];
}

namespace vtr::cxxabi {

unwind::section<unwind::native_arch::word> except_table() noexcept {
  using word = unwind::native_arch::word;
  return {std::span<const std::byte>(
              __gcc_except_table_start,
              static_cast<std::size_t>(__gcc_except_table_end - __gcc_except_table_start)),
          static_cast<word>(reinterpret_cast<std::uintptr_t>(__gcc_except_table_start))};
}

} // namespace vtr::cxxabi
