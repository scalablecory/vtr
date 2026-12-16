// The boundary capture (trace.hpp's awaited part; decision 0107 item 3): the wrap of
// coro's `vtr_coro_keep_exception`, which every vtr promise's `unhandled_exception` calls.
// A file of its own, so only a program that both links the capture and has coroutines
// pulls it from the archive (and with it coro's library, which defines the real function).
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <vtr/coro/async_frame.hpp>
#include <vtr/throw_trace/detail/attach.hpp>
#include <vtr/throw_trace/trace.hpp>

// NOLINTBEGIN(readability-identifier-naming,bugprone-reserved-identifier): the linker's names
extern "C" void __real_vtr_coro_keep_exception(vtr::async_frame* frame,
                                               std::exception_ptr* slot) noexcept;
// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)

namespace vtr::throw_trace {
namespace {

// The awaited frames from `frame` outward into `out` (max_frames of them), for
// detail::attach_awaited.
std::uint8_t walk_from(void* frame, std::uintptr_t* out, bool& out_more) noexcept {
  std::size_t at = 0;
  const std::size_t count = walk_awaiters(
      *static_cast<async_frame*>(frame), max_frames,
      [&](std::uintptr_t function) noexcept { out[at++] = function; }, out_more);
  return static_cast<std::uint8_t>(count);
}

} // namespace
} // namespace vtr::throw_trace

// NOLINTBEGIN(readability-identifier-naming,bugprone-reserved-identifier): the linker's names
// Every coroutine boundary of a program linked with the capture: stores the exception as
// the real function does, then gives the exception's record the chain from `frame`, if it
// has none yet (the innermost boundary the exception crosses is the first to ask).
extern "C" void __wrap_vtr_coro_keep_exception(vtr::async_frame* frame,
                                               std::exception_ptr* slot) noexcept {
  __real_vtr_coro_keep_exception(frame, slot);
  // libstdc++'s exception_ptr, which libraries/core/cxxabi implements too, is the thrown
  // object's address (the primary's, for a rethrown dependent exception).
  static_assert(sizeof(std::exception_ptr) == sizeof(void*));
  const void* object = nullptr;
  std::memcpy(&object, static_cast<const void*>(slot), sizeof object);
  if (object != nullptr)
    vtr::throw_trace::detail::attach_awaited(object, frame, vtr::throw_trace::walk_from);
}
// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)
