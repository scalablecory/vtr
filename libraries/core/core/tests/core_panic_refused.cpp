// A panic in constant evaluation does not compile (CMakeLists.txt's core_refuses): VTR_CASE 0 is
// an assertion that holds there, 1 one that does not, and 2 a panic itself.
#include <vtr/core/panic.hpp>

constexpr int checked(int n) {
  VTR_ASSERT(n > 0);
  return n;
}
constexpr int either(bool good) {
  if (!good)
    vtr::panic("not good");
  return 1;
}

static_assert(checked(1) + either(true) == 2);
#if VTR_CASE == 1
static_assert(checked(0) == 0);
#elif VTR_CASE == 2
static_assert(either(false) == 1);
#endif
