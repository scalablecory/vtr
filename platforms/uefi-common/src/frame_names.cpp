// The function names of a panic's and print_trace's frames (decision 0107 item 10): every
// 64-bit image carries its name table by default, so its serial log names each frame with
// no tool.
//
// Pay for use: the file is linked by the linker option with which cmake/vtr-native.cmake asks
// for `vtr_frame_name` (`NO_TRACE_NAMES` leaves it out). Naming `__trace_names` here is what
// makes the image carry the table (tools/image-builder/uefi.ld for elf2efi.py, the kernel's
// kernel.ld for kernel_names.py); runtime.cpp's and trace.cpp's frame lines call it through a
// weak reference, so an image without it prints addresses alone.
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/throw_trace/names.hpp>

// The linker script's: the image's first byte and its table.
// NOLINTBEGIN(readability-identifier-naming,bugprone-reserved-identifier): the linker's names
extern "C" const char __image_start[];
extern "C" const std::byte __trace_names[];
// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)

// Writes into `out` (`size` bytes, at least 2) the name of the function holding `pc`, then
// "+0x" and the offset into it, terminated; returns the length, or 0 (and `out` empty) when
// the image has no table or no function holds `pc`. `exact`: `pc` is the address of the
// instruction itself (an interrupted frame's), not a return address, which may follow the
// function's last call (so it is looked up one byte back).
extern "C" std::size_t vtr_frame_name(std::uintptr_t pc, bool exact, char* out,
                                      std::size_t size) noexcept {
  out[0] = '\0';
  const auto start = reinterpret_cast<std::uintptr_t>(__image_start);
  const std::uintptr_t look = exact ? pc : pc - 1;
  if (look < start || look - start > UINT32_MAX)
    return 0;
  const auto table = vtr::throw_trace::name_table::open_at(__trace_names);
  if (!table)
    return 0;
  constexpr std::size_t offset_room = 12; // "+0x", eight digits and the terminator
  if (size <= offset_room)
    return 0;
  std::uint32_t into = 0;
  const std::string_view name =
      table->function_at(static_cast<std::uint32_t>(look - start), {out, size - offset_room}, into);
  if (name.empty())
    return 0;
  into += exact ? 0 : 1;
  std::size_t at = name.size();
  out[at++] = '+';
  out[at++] = '0';
  out[at++] = 'x';
  char digits[8];
  std::size_t count = 0;
  do {
    digits[count++] = "0123456789abcdef"[into & 0xf];
    into >>= 4;
  } while (into != 0);
  while (count != 0)
    out[at++] = digits[--count];
  out[at] = '\0';
  return at;
}
