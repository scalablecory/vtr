// What sync::guarded needs in every build, an image without threads too: who is asking, and which
// values would lead back to an object that others use. sync::workers judges its jobs by the same.
#pragma once

#include <functional>
#include <ranges>
#include <type_traits>
#include <vtr/coro/task.hpp>

#if !__STDC_HOSTED__ && VTR_ALLOC_MAX_CPUS > 1
// The platform's index of the running core, as in vtr/allocators/pool.hpp.
extern "C" unsigned vtr_cpu_index() noexcept;
#endif

namespace vtr::sync::detail {

// An address that no other thread has that runs now. In an image, which has no threads, each core
// has one. The hosted one is in src/threads.cpp.
#if __STDC_HOSTED__
[[nodiscard]] const void* this_thread() noexcept;
#else
[[nodiscard]] inline const void* this_thread() noexcept {
#if VTR_ALLOC_MAX_CPUS > 1
  static constinit char core[VTR_ALLOC_MAX_CPUS]{};
  return &core[vtr_cpu_index()];
#else
  static constinit char core = 0;
  return &core;
#endif
}
#endif

template <class T>
inline constexpr bool is_task = false;
template <class T>
inline constexpr bool is_task<task<T>> = true;

// An argument, as it is given, whose copy only points to something: a std::span, a
// std::string_view, a std::ref.
template <class T>
inline constexpr bool is_reference_wrapper = false;
template <class T>
inline constexpr bool is_reference_wrapper<std::reference_wrapper<T>> = true;
template <class Given, class T = std::decay_t<Given>>
inline constexpr bool only_points =
    std::ranges::enable_borrowed_range<T> || is_reference_wrapper<T>;

} // namespace vtr::sync::detail
