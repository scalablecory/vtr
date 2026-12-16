// A description's names are checked when it is built (fields.hpp, decision 0110 item 2): one
// refusal per VTR_CASE, each failing with the diagnostic its CMake test expects
// (CMakeLists.txt); case 0 must compile.
#include <vtr/json/fields.hpp>

namespace {
struct pair {
  int first = 0;
  int second = 0;
};

#if VTR_CASE == 0
[[maybe_unused]] constexpr auto description =
    vtr::json::fields("x", &pair::first, "y", &pair::second);
#elif VTR_CASE == 1
[[maybe_unused]] constexpr auto description = vtr::json::fields("x\"", &pair::first);
#elif VTR_CASE == 2
[[maybe_unused]] constexpr auto description =
    vtr::json::fields("x", &pair::first, "x", &pair::second);
#elif VTR_CASE == 3
// A type with no members (an empty object) is described too: this case must compile.
[[maybe_unused]] constexpr auto description = vtr::json::fields();
#elif VTR_CASE == 4
[[maybe_unused]] constexpr auto description =
    vtr::json::fields("x", &pair::first, "y", &pair::first);
#endif
} // namespace
