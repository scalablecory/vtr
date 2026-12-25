// Fuzzes line_reader with any text cut anywhere, against a reference that reads the text
// letter by letter: the same lines, the same rest, and a refusal at the same length.
//
// The first byte of the input is the longest line, 0 to 63. After that each packet has a byte
// that says how long it is, 0 to 255.
#include "line_reference.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  const std::size_t limit = data[0] % 64;
  std::string_view input(reinterpret_cast<const char*>(data + 1), size - 1);

  // Of exactly this size on the heap, so that AddressSanitizer sees a byte too many.
  const auto room = std::make_unique<std::byte[]>(limit);
  vtr::line_reader reader(vtr::lease::borrow({room.get(), limit}));
  std::string text;
  vtr::testing::lines_read got;
  while (!input.empty()) {
    const std::size_t wanted = static_cast<unsigned char>(input.front());
    input.remove_prefix(1);
    const std::string_view packet = input.substr(0, std::min(wanted, input.size()));
    input.remove_prefix(packet.size());
    text += packet;
    vtr::testing::feed(reader, packet, got);
  }
  vtr::testing::finish(reader, got);
  if (got != vtr::testing::reference_lines(text, limit))
    __builtin_trap();
  return 0;
}
