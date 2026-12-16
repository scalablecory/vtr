// Fuzzes the name table's reader: any bytes are opened, and every lookup of an opened table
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
  const auto table = vtr::throw_trace::name_table::open({bytes.get(), size});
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
