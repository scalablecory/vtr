// `format_float` (floating.hpp).
#include <bit>
#include <cstdint>
#include <vtr/charconv/detail/number_text.hpp>
#include <vtr/charconv/floating.hpp>

namespace vtr::charconv {

std::size_t format_float(float value, std::span<char, max_float_chars> out) noexcept {
  const auto bits = std::bit_cast<std::uint32_t>(value);
  return detail::shortest_text(bits & ~std::uint32_t{0} >> 1, bits >> 31 != 0, detail::binary32,
                               out.data());
}

} // namespace vtr::charconv
