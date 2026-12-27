// The tables' number reader (detail/numbers.hpp).
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/throw_trace/detail/numbers.hpp>

namespace vtr::throw_trace::detail {

// Never inlined, as the line table's `block` and `inlined`, and the callers are cold (built for
// size): a failure's page or log has time, and an image pays for every copy.
[[gnu::noinline]] std::uint32_t number_reader::number() noexcept {
  std::uint32_t value = 0;
  for (unsigned shift = 0; shift < 35; shift += 7) {
    if (bytes.empty()) {
      past = true;
      return 0;
    }
    const auto c = static_cast<std::uint32_t>(bytes.front());
    bytes = bytes.subspan(1);
    value |= (c & 127U) << shift;
    if (c < 128)
      break;
  }
  return value;
}

std::int32_t number_reader::difference() noexcept {
  const std::uint32_t folded = number();
  return static_cast<std::int32_t>((folded >> 1) ^ (0U - (folded & 1U)));
}

} // namespace vtr::throw_trace::detail
