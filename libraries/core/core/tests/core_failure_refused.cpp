// Compiled only, one VTR_CASE at a time (core_failure_refused_N in CMakeLists.txt): what
// failure.hpp refuses. Case 0 is what it takes.
#include <vtr/core/failure.hpp>

#if VTR_CASE == 1
constexpr std::size_t codes = 3; // one more than the list has
#elif VTR_CASE == 2
constexpr std::size_t codes = 1; // one less
#else
constexpr std::size_t codes = 2;
#endif

#if VTR_CASE == 5
enum class error { torn = 1, wet };
#else
enum class error : unsigned char { torn = 1, wet };
#endif
constexpr vtr::error_list<error, codes> errors_of(error) noexcept {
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
