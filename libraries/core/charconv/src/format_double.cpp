// `format_double` (floating.hpp).
#include <bit>
#include <cstdint>
#include <vtr/charconv/detail/number_text.hpp>
#include <vtr/charconv/floating.hpp>

namespace vtr::charconv {

std::size_t format_double(double value, std::span<char, max_double_chars> out) noexcept {
  const auto bits = std::bit_cast<std::uint64_t>(value);
  return detail::shortest_text(bits & ~std::uint64_t{0} >> 1, bits >> 63 != 0, detail::binary64,
                               out.data());
}

} // namespace vtr::charconv
