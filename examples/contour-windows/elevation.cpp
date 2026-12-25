// contour.exe with an administrator's rights; contract in elevation.hpp.
#include "elevation.hpp"

#include <charconv>
#include <cstdint>
#include <utility>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
// Behind windows.h:
#include <objbase.h>
#include <shellapi.h>

namespace elevation {
namespace {
std::wstring wide(const std::string& text) {
  std::wstring made(text.size(), L'\0'); // never longer than its UTF-8
  const int units = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                        made.data(), static_cast<int>(made.size()));
  made.resize(static_cast<std::size_t>(units));
  return made;
}
std::wstring this_program() {
  std::wstring path(32768, L'\0'); // the longest that there is
  path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
  return path;
}

// What the pipe has now goes to `said`.
void read_all(HANDLE pipe, const std::function<void(const std::string&)>& said) {
  DWORD there = 0;
  while (PeekNamedPipe(pipe, nullptr, 0, nullptr, &there, nullptr) != 0 && there != 0) {
    std::string text(there, '\0');
    DWORD read = 0;
    if (ReadFile(pipe, text.data(), there, &read, nullptr) == 0)
      return;
    text.resize(read);
    said(text);
  }
}
} // namespace

void start_safely(bool administrator) {
  SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
  wchar_t system[MAX_PATH], windows[MAX_PATH];
  if (GetSystemDirectoryW(system, MAX_PATH) == 0 ||
      GetSystemWindowsDirectoryW(windows, MAX_PATH) == 0)
    return;
  SetCurrentDirectoryW(system);
  if (!administrator)
    return;
  // Windows' own libraries read some of these. Everything else that the user has goes too.
  wchar_t* const all = GetEnvironmentStringsW();
  std::vector<std::wstring> names;
  for (const wchar_t* each = all; each != nullptr && *each != 0; each += wcslen(each) + 1)
    if (const wchar_t* const equals = wcschr(each + 1, L'='); equals != nullptr)
      names.emplace_back(each, equals);
  if (all != nullptr)
    FreeEnvironmentStringsW(all);
  for (const auto& name : names)
    SetEnvironmentVariableW(name.c_str(), nullptr);
  const std::wstring temporary = std::wstring(windows) + L"\\Temp";
  const std::wstring drive(windows, 2);
  for (const auto& [name, value] : {std::pair<const wchar_t*, const wchar_t*>{L"PATH", system},
                                    {L"SystemDrive", drive.c_str()},
                                    {L"SystemRoot", windows},
                                    {L"windir", windows},
                                    {L"TEMP", temporary.c_str()},
                                    {L"TMP", temporary.c_str()}})
    SetEnvironmentVariableW(name, value);
}

int run_again(const std::vector<std::string>& words,
              const std::function<void(const std::string&)>& said) {
  HANDLE from = nullptr, to = nullptr;
  constexpr DWORD room = 64 * 1024; // all that is said is some hundred bytes
  if (CreatePipe(&from, &to, nullptr, room) == 0)
    return -1;
  std::wstring line = wide(for_word) + L" " + std::to_wstring(GetCurrentProcessId()) + L" " +
                      std::to_wstring(reinterpret_cast<std::uintptr_t>(to));
  for (const auto& word : words) // none has a quote: verbs, and Windows' name of an output
    line += L" \"" + wide(word) + L"\"";
  const std::wstring program = this_program();
  // Windows' shell may use COM for it.
  const HRESULT ready = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  SHELLEXECUTEINFOW how{};
  how.cbSize = sizeof how;
  how.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
  how.lpVerb = L"runas";
  how.lpFile = program.c_str();
  how.lpParameters = line.c_str();
  how.nShow = SW_HIDE;
  int status = -1;
  if (ShellExecuteExW(&how) != 0 && how.hProcess != nullptr) {
    while (WaitForSingleObject(how.hProcess, 100) == WAIT_TIMEOUT)
      read_all(from, said);
    read_all(from, said);
    DWORD ended = 1;
    GetExitCodeProcess(how.hProcess, &ended);
    status = static_cast<int>(ended);
    CloseHandle(how.hProcess);
  }
  if (SUCCEEDED(ready))
    CoUninitialize();
  CloseHandle(from);
  CloseHandle(to);
  return status;
}

speaker::speaker(const std::string& process, const std::string& pipe) noexcept {
  DWORD id = 0;
  std::uintptr_t there = 0;
  std::from_chars(process.data(), process.data() + process.size(), id);
  std::from_chars(pipe.data(), pipe.data() + pipe.size(), there);
  const HANDLE other = OpenProcess(PROCESS_DUP_HANDLE, FALSE, id);
  if (other == nullptr)
    return;
  HANDLE mine = nullptr;
  // For writing alone, whatever it is there.
  if (DuplicateHandle(other, reinterpret_cast<HANDLE>(there), GetCurrentProcess(), &mine,
                      GENERIC_WRITE, FALSE, 0) != 0 &&
      GetFileType(mine) == FILE_TYPE_PIPE)
    pipe_ = mine;
  else if (mine != nullptr)
    CloseHandle(mine);
  CloseHandle(other);
}
speaker::~speaker() {
  if (pipe_ != nullptr)
    CloseHandle(pipe_);
}
void speaker::say(const std::string& text) noexcept {
  DWORD written = 0;
  if (pipe_ != nullptr)
    WriteFile(pipe_, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
}
} // namespace elevation
