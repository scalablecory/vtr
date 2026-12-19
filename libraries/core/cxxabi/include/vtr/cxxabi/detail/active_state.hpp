// Compile-time runtime composition. The isolated lifetime fixture selects a five-slot
// typed owner; ordinary images keep their concrete four-slot state and accessor.
#pragma once

#include <vtr/cxxabi/abi.hpp>

namespace vtr::cxxabi {

#if defined(VTR_CXXABI_STRESS)
template <>
basic_core_state<5>& configured_core_state<5>() noexcept;
using active_state = basic_core_state<5>;
inline active_state& active_core_state() noexcept { return configured_core_state<5>(); }
// NOLINTNEXTLINE(noreturn-nothrow): no exception leaves the terminating path
[[noreturn]] void unhandled(active_state& state, unwind::exception_header* header) noexcept;
#else
using active_state = core_state;
inline active_state& active_core_state() noexcept { return this_core_state(); }
#endif

} // namespace vtr::cxxabi
