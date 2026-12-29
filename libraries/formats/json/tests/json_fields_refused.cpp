// What does not compile, and what the compiler says then: one refusal per VTR_CASE, each
// failing with the diagnostic its CMake test expects (CMakeLists.txt). First a description's
// names, checked when it is built (fields.hpp, decision 0110 item 2; cases 0 and 3 must
// compile), then what `members` and the one-line `read` refuse (decision 0255).
#if VTR_CASE < 6
#include <vtr/json/fields.hpp>
#else
#include <string>
#include <string_view>
#include <unordered_map>
#include <vtr/json/json.hpp>
#endif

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
#elif VTR_CASE == 5 // one member twice, once with a word around it
[[maybe_unused]] constexpr auto description =
    vtr::json::fields("x", &pair::first, "y", vtr::json::or_default(&pair::first));
#elif VTR_CASE == 6
struct made {
  explicit made(int n) : count(n) {}
  int count;
  static constexpr auto json = vtr::json::members();
};
[[maybe_unused]] constexpr auto description = vtr::json::description_of<made>();
#elif VTR_CASE == 7
struct derived : pair {
  int third = 0;
  static constexpr auto json = vtr::json::members();
};
[[maybe_unused]] constexpr auto description = vtr::json::description_of<derived>();
#elif VTR_CASE == 8
struct with_array {
  int list[3] = {};
  int after = 0;
  static constexpr auto json = vtr::json::members();
};
[[maybe_unused]] constexpr auto description = vtr::json::description_of<with_array>();
#elif VTR_CASE == 9
struct too_many {
  int a1, a2, a3, a4, a5, a6, a7, a8, b1, b2, b3, b4, b5, b6, b7, b8;
  int c1, c2, c3, c4, c5, c6, c7, c8, d1, d2, d3, d4, d5, d6, d7, d8, last;
  static constexpr auto json = vtr::json::members();
};
[[maybe_unused]] constexpr auto description = vtr::json::description_of<too_many>();
#elif VTR_CASE == 10
struct other {
  int count = 0;
  static constexpr auto json = vtr::json::members(vtr::json::or_default(&pair::first));
};
[[maybe_unused]] constexpr auto description = vtr::json::description_of<other>();
#elif VTR_CASE == 11
struct borrowed {
  std::string_view name;
  static constexpr auto json = vtr::json::members();
};
[[maybe_unused]] const auto got = vtr::json::read<borrowed>("{}");
#elif VTR_CASE == 12
struct hashed {
  std::unordered_map<std::string, int> names;
  static constexpr auto json = vtr::json::members();
};
[[maybe_unused]] const auto got = vtr::json::read<hashed>("{}");
#elif VTR_CASE == 13
struct unknown {
  void* pointer = nullptr;
  static constexpr auto json = vtr::json::members();
};
[[maybe_unused]] const auto got = vtr::json::read<unknown>("{}");
#elif VTR_CASE == 14
struct limited {
  int count = 0;
  static constexpr auto json = vtr::json::members(vtr::json::at_most(3, &limited::count));
};
[[maybe_unused]] const auto got = vtr::json::read<limited>("{}");
#elif VTR_CASE == 19
struct never_empty {
  int count = 0;
  static constexpr auto json = vtr::json::members(vtr::json::null_when_empty(&never_empty::count));
};
[[maybe_unused]] constexpr auto description = vtr::json::description_of<never_empty>();
#elif VTR_CASE >= 15
enum class level { debug, info };
#if VTR_CASE == 15
[[maybe_unused]] constexpr auto list =
    vtr::json::names("debug", level::debug, "debug", level::info);
#elif VTR_CASE == 16
[[maybe_unused]] constexpr auto list =
    vtr::json::names("debug", level::debug, "info", level::debug);
#elif VTR_CASE == 17
enum class other { info };
[[maybe_unused]] constexpr auto list = vtr::json::names("debug", level::debug, "info", other::info);
#elif VTR_CASE == 18
struct log {
  level at = level::info;
  static constexpr auto json = vtr::json::members();
};
[[maybe_unused]] const auto got = vtr::json::read<log>("{}");
#endif
#endif
} // namespace
