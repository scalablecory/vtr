// Fuzzes the name table's reader: any bytes are opened, as a table and as a file with one
// appended (`appended_at` places it inside the file), and every lookup of an opened table
// stays inside it (an exact-size heap copy, so a read past its end is ASan's) and writes no
// more than its buffer.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <vtr/throw_trace/names.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const auto bytes = std::make_unique<std::byte[]>(size);
  if (size != 0)
    std::memcpy(bytes.get(), data, size);
  // The input as a file with a table appended: its footer, if any, places the table
  // inside the file, after a program part, and that table is opened as the reader does.
  using vtr::throw_trace::name_table;
  if (size >= name_table::footer_bytes) {
    const std::span<const std::byte, name_table::footer_bytes> footer(
        bytes.get() + size - name_table::footer_bytes, name_table::footer_bytes);
    if (const auto at = name_table::appended_at(footer, size)) {
      if (*at > size - name_table::footer_bytes - name_table::header_bytes)
        __builtin_trap();
      const auto appended =
          name_table::open({bytes.get() + *at, size - name_table::footer_bytes - *at});
      if (appended && appended->size_bytes() > size - name_table::footer_bytes - *at)
        __builtin_trap();
    }
  }
  const auto table = name_table::open({bytes.get(), size});
  if (!table)
    return 0;
  if (table->size_bytes() > size)
    __builtin_trap();
  // Offsets from the input's last bytes, and a few fixed ones.
  std::uint32_t probes[6] = {0, 1, 0x100, 0x1000, 0xffffffff, 0};
  if (size >= 4)
    std::memcpy(&probes[5], data + size - 4, 4);
  char out[40];
  for (const std::uint32_t at : probes) {
    std::uint32_t into = 0;
    if (table->function_at(at, out, into).size() > sizeof out)
      __builtin_trap();
    if (table->type_at(at, out).size() > sizeof out)
      __builtin_trap();
  }
  return 0;
}
