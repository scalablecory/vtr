// Fuzzes request_parser against head_parser (fuzz/request_oracle.hpp). Whole, with the field
// entries' room derived from the last byte (none to 128 entries, the same for both), it must
// give head_parser's outcome, refusals of the arena included. Cut at two offsets derived from
// the input, and (for an input of up to 512 bytes) one byte per buffer, with room for every
// copy, it must give head_parser's outcome with the same room.
#include "request_oracle.hpp"
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace {
using vtr::http::fuzzing::outcome;

void check(const outcome& got, const outcome& expected) {
  if (!(got == expected))
    __builtin_trap();
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  namespace fuzzing = vtr::http::fuzzing;
  if (size == 0 || size > 8192)
    return 0;
  constexpr std::uint32_t max_head = 4096;
  const std::size_t room = data[size - 1] % 129 * sizeof(vtr::http::field);
  const std::span<const char> input(reinterpret_cast<const char*>(data), size);

  const std::span<const char> whole[] = {input};
  check(fuzzing::by_request_parser(whole, max_head, room),
        fuzzing::by_head_parser(input, max_head, room));

  constexpr std::size_t plenty = fuzzing::plenty_for(max_head);
  const outcome expected = fuzzing::by_head_parser(input, max_head, plenty);
  // Two cuts from a hash of the input, so the corpus need not encode them.
  std::uint64_t h = 1469598103934665603U;
  for (std::size_t i = 0; i < size; ++i)
    h = (h ^ data[i]) * 1099511628211U;
  std::size_t a = h % (size + 1), b = (h >> 32) % (size + 1);
  if (a > b)
    std::swap(a, b);
  const std::span<const char> three[] = {input.first(a), input.subspan(a, b - a), input.subspan(b)};
  check(fuzzing::by_request_parser(three, max_head, plenty), expected);

  if (size <= 512) {
    std::vector<std::span<const char>> bytes;
    for (std::size_t i = 0; i < size; ++i)
      bytes.push_back(input.subspan(i, 1));
    check(fuzzing::by_request_parser(bytes, max_head, plenty), expected);
  }
  return 0;
}
