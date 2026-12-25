// `shortest` of a double (floating.hpp).
#include <vtr/charconv/detail/not_finite.hpp>
#include <vtr/charconv/floating.hpp>

namespace vtr::charconv::detail {

std::size_t write_shortest(double value, std::span<char, max_double_chars> out) noexcept {
  return is_finite(value) ? format_double(value, out) : write_not_finite(value, out.data());
}

} // namespace vtr::charconv::detail
