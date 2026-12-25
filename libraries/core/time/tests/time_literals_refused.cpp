// What a literal of time refuses when it is compiled (time.hpp): one refusal per VTR_CASE,
// each failing with what its CMake test expects (CMakeLists.txt); case 0 must compile.
#include <vtr/time/time.hpp>

using namespace vtr;

#if VTR_CASE == 0
constexpr time::duration taken = 2562047_h; // the last whole hour that fits
#elif VTR_CASE == 1
constexpr time::duration taken = 2562048_h;
#else
constexpr time::duration taken = 0.5_s;
#endif
static_assert(taken > time::duration::zero());
