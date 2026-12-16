// The boundary every promise's unhandled_exception calls (async_frame.hpp, decision 0107
// item 3): out of line and shared, so each handler carries a call rather than the
// exception_ptr code, and throw-trace's capture can wrap it (`--wrap`).
#include <exception>
#include <vtr/coro/async_frame.hpp>

extern "C" void vtr_coro_keep_exception(vtr::async_frame* frame,
                                        std::exception_ptr* slot) noexcept {
  (void)frame;
  *slot = std::current_exception();
}
