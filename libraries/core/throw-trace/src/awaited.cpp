// The boundary capture (trace.hpp's awaited part; decision 0107 item 3): the wrap of
// coro's `vtr_coro_keep_exception`, which every vtr promise's `unhandled_exception` calls.
// A file of its own, so only a program that both links the capture and has coroutines
// pulls it from the archive (and with it coro's library, which defines the real function).
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <vtr/coro/async_frame.hpp>
#include <vtr/throw_trace/attach.hpp>
#ifdef _WIN32
#include <vtr/throw_trace/microsoft_abi.hpp>
#endif
#include <vtr/throw_trace/trace.hpp>

// NOLINTBEGIN(readability-identifier-naming,bugprone-reserved-identifier): the linker's names
extern "C" void __real_vtr_coro_keep_exception(std::exception_ptr* slot) noexcept;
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
// the real function does, then gives the exception's record the chain from the header
// `slot` belongs to, if it has none yet (the innermost boundary the exception crosses is
// the first to ask).
extern "C" void __wrap_vtr_coro_keep_exception(std::exception_ptr* slot) noexcept {
  __real_vtr_coro_keep_exception(slot);
  const void* object = nullptr;
#ifdef _WIN32
  // The slot's own copy of the exception, to which the capture gave the throw's record.
  if (const std::byte* const record = vtr::throw_trace::microsoft::record_of(slot))
    object = vtr::throw_trace::microsoft::object_of(record);
#else
  // libstdc++'s exception_ptr, which libraries/core/cxxabi implements too, is the thrown
  // object's address (the primary's, for a rethrown dependent exception).
  static_assert(sizeof(std::exception_ptr) == sizeof(void*));
  std::memcpy(&object, static_cast<const void*>(slot), sizeof object);
#endif
  if (object != nullptr)
    vtr::throw_trace::detail::attach_awaited(object, vtr::header_of(slot),
                                             vtr::throw_trace::walk_from);
}
// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)

#if VTR_ASYNC_FRAMES
// The full tier (decision 0107 item 4): the throw's wrap (capture.cpp) walks from the frame that
// runs on this core, which throws, before any boundary does. None when no coroutine runs.
extern "C" std::uint8_t vtr_throw_trace_walk_current(std::uintptr_t* out, bool& out_more) noexcept {
  out_more = false;
  vtr::async_frame* const current = vtr::detail::current_frame();
  return current != nullptr ? vtr::throw_trace::walk_from(current, out, out_more) : 0;
}
#endif
