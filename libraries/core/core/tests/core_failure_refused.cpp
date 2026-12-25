// Compiled only, one case at a time (core_failure_refused_N in CMakeLists.txt): what
// failure.hpp refuses. Case 0 is what it takes.
#include <vtr/core/failure.hpp>

enum class error : unsigned char { torn = 1, wet };
constexpr vtr::error_list<error, VTR_CASE == 1   ? 3
                                 : VTR_CASE == 2 ? 1
                                                 : 2>
errors_of(error) noexcept {
  return {"book", {{error::torn, "torn"}, {error::wet, "wet"}}};
}

void refused() {
#if VTR_CASE == 3
  vtr::raise<vtr::state_conflict>();
#elif VTR_CASE == 4
  vtr::raise<vtr::connection_failure>(error::wet);
#else
  vtr::raise<vtr::malformed_data>(error::wet);
#endif
}
