// What bytes.hpp refuses when it is compiled: one refusal per VTR_CASE, each failing with the
// text that its CMake test expects (CMakeLists.txt); case 0 must compile.
#include <cstdint>
#include <vtr/core/bytes.hpp>

constexpr std::array<std::byte, 4> four{};

#if VTR_CASE == 0
constexpr auto number = vtr::from_be<std::uint32_t>(four);
#elif VTR_CASE == 1 // two bytes too many
constexpr auto number = vtr::from_be<std::uint16_t>(four);
#elif VTR_CASE == 2 // a bool is no number
constexpr auto number = vtr::to_be(true);
#else               // a length that is known only when the program runs
constexpr auto number = vtr::from_le<std::uint32_t>(std::span<const std::byte>(four));
#endif
static_assert(sizeof(number) != 0);
