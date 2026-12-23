// Windows' I/O ring functions, found when the first ring is made: a program that links this
// library also starts on a Windows without them. Tests replace them to make them fail.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <ioringapi.h>

namespace vtr::ioring {

struct system_functions {
  decltype(&::QueryIoRingCapabilities) capabilities = nullptr;
  decltype(&::CreateIoRing) create = nullptr;
  decltype(&::GetIoRingInfo) info = nullptr;
  decltype(&::IsIoRingOpSupported) supported = nullptr;
  decltype(&::SetIoRingCompletionEvent) set_event = nullptr;
  decltype(&::SubmitIoRing) submit = nullptr;
  decltype(&::PopIoRingCompletion) pop = nullptr;
  decltype(&::CloseIoRing) close = nullptr;
  decltype(&::BuildIoRingReadFile) read = nullptr;
  decltype(&::BuildIoRingWriteFile) write = nullptr;
  decltype(&::BuildIoRingCancelRequest) cancel = nullptr;
  decltype(&::BuildIoRingRegisterBuffers) register_buffers = nullptr;
  decltype(&::TrySubmitThreadpoolCallback) start_work = nullptr;

  // Whether every function was found.
  [[nodiscard]] bool complete() const noexcept;
};

// The functions every ring uses. Null members: this Windows lacks them.
system_functions& functions() noexcept;

} // namespace vtr::ioring
