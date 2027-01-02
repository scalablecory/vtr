// The boundary every promise's unhandled_exception calls (async_frame.hpp, decision 0107
// item 3): out of line and shared, so each handler carries a call rather than the
// exception_ptr code, and throw-trace's capture can wrap it (`--wrap`). Its second name,
// vtr_coro_store_exception, is the same code, which the capture leaves alone: the store into
// a slot outside any header (a group child's). In a hosted program a std::bad_alloc is not
// kept: it ends the program here (decision 0295).
// With the full tier (items 4 and 5): each core's current frame, and the out-of-line part of a
// task's await, which records where the awaiting coroutine waits.
#include <cstdint>
#include <exception>
#include <vtr/core/bad_alloc.hpp>
#include <vtr/coro/async_frame.hpp>

extern "C" void vtr_coro_keep_exception(std::exception_ptr* slot) noexcept {
  vtr::end_on_bad_alloc();
  *slot = std::current_exception();
}

extern "C" void vtr_coro_store_exception(std::exception_ptr* slot) noexcept
    __attribute__((alias("vtr_coro_keep_exception")));

#if VTR_ASYNC_FRAMES
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables): the per-core state itself
extern "C" {
#if __STDC_HOSTED__
constinit thread_local vtr::async_frame* vtr_async_current = nullptr;
#else
constinit vtr::async_frame* vtr_async_current[VTR_ALLOC_MAX_CPUS] = {};
#endif
}
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)

// Never inlined: its return address is the await's, in the caller's code (the header).
extern "C" [[gnu::noinline]] void vtr_async_await(vtr::async_frame* caller,
                                                  vtr::async_frame* awaited) noexcept {
  awaited->site = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
  vtr::detail::async_leave(*caller);
}
#endif
