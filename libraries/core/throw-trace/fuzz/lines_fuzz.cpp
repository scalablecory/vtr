// Fuzzes the line table's reader: any bytes are opened (an exact-size heap copy, so that a read
// past their end is ASan's), and every lookup of an opened table ends, outward through inlined
// calls of ever smaller numbers, and writes no more than its buffer.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vtr/throw_trace/lines.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const auto bytes = std::make_unique<std::byte[]>(size);
  if (size != 0)
    std::memcpy(bytes.get(), data, size);
  const auto table = vtr::throw_trace::line_table::open({bytes.get(), size});
  if (!table)
    return 0;
  if (table->size_bytes() > size)
    __builtin_trap();
  char out[40];
  // The offsets of the first calls' multiples of 16 (the seed's), and one from the input's end.
  std::uint32_t last = 0;
  std::memcpy(&last, data + size - 4, 4);
  for (std::uint32_t i = 0; i < 40; ++i) {
    const std::uint32_t offset = i == 0 ? last : 0x30 * i;
    auto at = table->call_returning_to(offset);
    for (const std::uint32_t level : {0U, 1U, 2U, last}) {
      const std::size_t name = table->inlined_at(offset, level, out).size();
      if (name > sizeof out || table->place_at(offset, level, out).size() > sizeof out)
        __builtin_trap();
      // The text lies in the table: a copy of it reads each byte.
      const std::string_view source = table->source_at(offset, level);
      if (source.size() > size)
        __builtin_trap();
      const std::string copy(source);
      if (!at && (!copy.empty() || name != 0))
        __builtin_trap();
    }
    while (at) {
      if (table->file(at->file, out).size() > sizeof out)
        __builtin_trap();
      const auto call = table->inlined(at->inlined);
      if (!call)
        break;
      if (table->function(call->function, out).size() > sizeof out ||
          call->at.inlined >= at->inlined)
        __builtin_trap();
      at = call->at;
    }
  }
  return 0;
}
