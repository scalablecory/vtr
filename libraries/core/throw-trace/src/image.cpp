// What the printer asks of an image (printer.hpp): the board's console, the tables that
// tools/image-builder/elf2efi.py writes into a UEFI image, and the image's identity. Naming
// `__trace_names` here is what makes the image carry them (tools/image-builder/uefi.ld), so
// only an image that prints does.
//
// A 32-bit image has no tables, and runs where it was linked: its frames are the addresses
// of its ELF, which tools/symbolize/symbolize.py names as they are.
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/throw_trace/printer.hpp>

// The platform's (its src/runtime.cpp): the console, and the image line of its panic. The
// linker script's: the image's first byte, its end, and the tables.
// NOLINTBEGIN(readability-identifier-naming,bugprone-reserved-identifier): the linker's names
extern "C" void vtr_console_write(const char* text, std::size_t size) noexcept;
#if __SIZEOF_POINTER__ == 8
extern "C" std::size_t vtr_image_line(char* out, std::size_t size) noexcept;
extern "C" const char __image_start[];
extern "C" const char __image_end[];
extern "C" const std::byte __trace_names[];
#endif
// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)

namespace vtr::throw_trace::detail {

program this_program() noexcept {
#if __SIZEOF_POINTER__ == 8
  program own{.names = name_table::open_at(__trace_names),
              .lines = {},
              .start = reinterpret_cast<std::uintptr_t>(__image_start),
              .end = reinterpret_cast<std::uintptr_t>(__image_end)};
  if (own.names && own.names->lines_follow())
    own.lines = line_table::open_at(__trace_names + own.names->size_bytes());
  return own;
#else
  return {.names = {}, .lines = {}, .start = 0, .end = UINTPTR_MAX};
#endif
}

loaded_file file_at(std::uintptr_t) noexcept { return {}; }

std::string_view program_line([[maybe_unused]] std::span<char> out) noexcept {
#if __SIZEOF_POINTER__ == 8
  return {out.data(), vtr_image_line(out.data(), out.size())};
#else
  return {};
#endif
}

void write_line(std::string_view text) noexcept { vtr_console_write(text.data(), text.size()); }

} // namespace vtr::throw_trace::detail
