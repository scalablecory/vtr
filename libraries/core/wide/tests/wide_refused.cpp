// What does not compile, and what the compiler says of it (wide_refused_N, CMakeLists.txt).
#include <cstdint>
#include <vtr/wide/wide.hpp>

vtr::wide::uint128 total(vtr::wide::uint128 sum, std::int64_t change) {
#if VTR_CASE == 1 // it may be negative
  return sum + change;
#elif VTR_CASE == 2
  return (void)change, sum + -1;
#elif VTR_CASE == 3
  return (void)change, sum * 1.5;
#else
  return sum + static_cast<std::uint64_t>(change) + 1;
#endif
}
