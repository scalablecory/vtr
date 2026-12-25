// What windows.hpp asks of the system.
#include <vtr/gheap/windows.hpp>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

namespace vtr::gheap {

void thread_sync::relax() noexcept {
  // SwitchToThread finds only a thread that is ready on this processor. Without one, the
  // holder may wait for a processor elsewhere, or have a lower priority: sleep, so that it
  // gets one.
  if (!::SwitchToThread())
    ::Sleep(1);
}

std::uint64_t tick_clock::now_ms() noexcept { return ::GetTickCount64(); }

} // namespace vtr::gheap
