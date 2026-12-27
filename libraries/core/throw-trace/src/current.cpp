// The coroutines of a panic (decision 0107 item 4, with the full tier): `vtr_panic_async_trace`,
// which vtr::panic calls in a hosted program and the platform's panic handler in an image (both
// through a weak reference), prints the frame that runs on this core and those that wait for it.
// Linked by the capture's `-u` (CMakeLists.txt), so every program with the capture has it and
// others pay nothing. Built only with the option.
#include <cstddef>
#include <cstdint>
#include <vtr/coro/async_frame.hpp>
#include <vtr/throw_trace/printer.hpp>
#include <vtr/throw_trace/trace.hpp>

namespace vtr::throw_trace::detail {

void print_current_tasks(std::string_view heading) noexcept {
  async_frame* const current = vtr::detail::current_frame();
  if (current == nullptr)
    return;
  std::uintptr_t frames[max_frames];
  std::size_t count = 0;
  bool more = false;
  walk_awaiters(
      *current, max_frames, [&](std::uintptr_t function) noexcept { frames[count++] = function; },
      more);
  print_tasks(heading, frames, count, more);
}

} // namespace vtr::throw_trace::detail

extern "C" void vtr_panic_async_trace() noexcept {
  vtr::throw_trace::detail::print_current_tasks("in these tasks (the running one first):");
}
