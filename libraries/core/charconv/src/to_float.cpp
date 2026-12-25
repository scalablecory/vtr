// `to_float`: a number's text as the nearest float (detail/number_text.hpp says how).
#include <vtr/charconv/detail/number_text.hpp>
#include <vtr/charconv/floating.hpp>

namespace vtr::charconv {

std::expected<float, error> to_float(std::string_view text) noexcept {
  return detail::read<float>(text);
}

} // namespace vtr::charconv
