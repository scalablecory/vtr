// `to_double`: a number's text as the nearest double (detail/number_text.hpp says how).
#include <vtr/charconv/detail/number_text.hpp>
#include <vtr/charconv/floating.hpp>

namespace vtr::charconv {

std::expected<double, error> to_double(std::string_view text) noexcept {
  return detail::read<double>(text);
}

} // namespace vtr::charconv
