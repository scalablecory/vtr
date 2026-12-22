// The boundary every promise's unhandled_exception calls (async_frame.hpp, decision 0107
// item 3): out of line and shared, so each handler carries a call rather than the
// exception_ptr code, and throw-trace's capture can wrap it (`--wrap`). Its second name,
// vtr_coro_store_exception, is the same code, which the capture leaves alone: the store into
// a slot outside any header (a group child's).
#include <exception>
#include <vtr/coro/async_frame.hpp>

extern "C" void vtr_coro_keep_exception(std::exception_ptr* slot) noexcept {
  *slot = std::current_exception();
}

extern "C" void vtr_coro_store_exception(std::exception_ptr* slot) noexcept
    __attribute__((alias("vtr_coro_keep_exception")));
