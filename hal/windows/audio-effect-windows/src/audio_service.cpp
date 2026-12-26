// Stopping and starting Windows' audio service; contract in audio_service.hpp.
#include "audio_service.hpp"

#include <cstddef>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace vtr::audio_effect::windows {
namespace {
constexpr const wchar_t* audio_service = L"Audiosrv";
constexpr int tries = 100; // of a tenth of a second each: 10 s for one service

struct service {
  explicit service(SC_HANDLE of) : is(of) {}
  ~service() {
    if (is != nullptr)
      CloseServiceHandle(is);
  }
  service(const service&) = delete;
  SC_HANDLE is;
};

bool comes_to(SC_HANDLE one, DWORD state) noexcept {
  for (int i = 0; i < tries; ++i) {
    SERVICE_STATUS now{};
    if (QueryServiceStatus(one, &now) == 0)
      return false;
    if (now.dwCurrentState == state)
      return true;
    Sleep(100);
  }
  SetLastError(ERROR_SERVICE_REQUEST_TIMEOUT);
  return false;
}

void stop(SC_HANDLE one) noexcept {
  SERVICE_STATUS now{};
  if (ControlService(one, SERVICE_CONTROL_STOP, &now) != 0)
    (void)comes_to(one, SERVICE_STOPPED);
}

// Returns Windows' number, or 0.
DWORD start(SC_HANDLE manager, const wchar_t* name) noexcept {
  const service one(OpenServiceW(manager, name, SERVICE_START | SERVICE_QUERY_STATUS));
  if (one.is == nullptr)
    return GetLastError();
  if (StartServiceW(one.is, 0, nullptr) == 0)
    if (const DWORD code = GetLastError(); code != ERROR_SERVICE_ALREADY_RUNNING)
      return code;
  return comes_to(one.is, SERVICE_RUNNING) ? 0 : GetLastError();
}

// The names of what depends on the service and runs.
std::vector<std::wstring> dependents_of(SC_HANDLE one) {
  DWORD bytes = 0, count = 0;
  EnumDependentServicesW(one, SERVICE_ACTIVE, nullptr, 0, &bytes, &count);
  // The texts lie behind the structures, in the same memory.
  std::vector<ENUM_SERVICE_STATUSW> found(bytes / sizeof(ENUM_SERVICE_STATUSW) + 1);
  std::vector<std::wstring> names;
  if (EnumDependentServicesW(one, SERVICE_ACTIVE, found.data(),
                             static_cast<DWORD>(found.size() * sizeof(ENUM_SERVICE_STATUSW)),
                             &bytes, &count) != 0)
    for (DWORD i = 0; i < count; ++i)
      names.emplace_back(found[i].lpServiceName);
  return names;
}
} // namespace

audio_paused::audio_paused() {
  const service manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
  const service audio(manager.is == nullptr ? nullptr
                                            : OpenServiceW(manager.is, audio_service,
                                                           SERVICE_STOP | SERVICE_QUERY_STATUS |
                                                               SERVICE_ENUMERATE_DEPENDENTS));
  if (audio.is == nullptr)
    return;
  others_ = dependents_of(audio.is);
  for (const auto& name : others_) {
    const service one(OpenServiceW(manager.is, name.c_str(), SERVICE_STOP | SERVICE_QUERY_STATUS));
    if (one.is != nullptr)
      stop(one.is);
  }
  stop(audio.is);
}

unsigned long audio_paused::resume() noexcept {
  if (!paused_)
    return 0;
  paused_ = false;
  const service manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
  if (manager.is == nullptr)
    return GetLastError();
  const DWORD code = start(manager.is, audio_service);
  for (const auto& name : others_)
    (void)start(manager.is, name.c_str()); // Windows starts these when they are needed, too
  return code;
}
} // namespace vtr::audio_effect::windows
