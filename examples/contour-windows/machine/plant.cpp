// plant.dll: what an unprivileged program could lay beside contour.exe under the name of a DLL of
// Windows. Where a program loads it, it leaves an empty file in C:\vtr\planted, named by the
// program, whether that has an administrator's rights, and the name it was loaded under. For the
// virtual machine of tools/winvm only: it does nothing elsewhere.
#include <cstdio>
#include <cwchar>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace {
const wchar_t* last_part(const wchar_t* path) {
  const wchar_t* const at = std::wcsrchr(path, L'\\');
  return at != nullptr ? at + 1 : path;
}
bool has_rights() {
  HANDLE token = nullptr;
  TOKEN_ELEVATION its{};
  DWORD size = 0;
  if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) == 0)
    return false;
  const BOOL told = GetTokenInformation(token, TokenElevation, &its, sizeof its, &size);
  CloseHandle(token);
  return told != 0 && its.TokenIsElevated != 0;
}
} // namespace

extern "C" BOOL WINAPI DllMain(HINSTANCE self, DWORD why, LPVOID /*unused*/) {
  wchar_t computer[MAX_COMPUTERNAME_LENGTH + 1]{};
  DWORD units = MAX_COMPUTERNAME_LENGTH + 1;
  if (why != DLL_PROCESS_ATTACH || GetComputerNameW(computer, &units) == 0 ||
      std::wcscmp(computer, L"VTR-TEST") != 0)
    return TRUE;
  wchar_t program[MAX_PATH]{}, own[MAX_PATH]{}, mark[3 * MAX_PATH];
  GetModuleFileNameW(nullptr, program, MAX_PATH - 1);
  GetModuleFileNameW(self, own, MAX_PATH - 1);
  std::swprintf(mark, sizeof mark / sizeof mark[0], L"C:\\vtr\\planted\\%ls %ls %ls",
                last_part(program), has_rights() ? L"administrator" : L"user", last_part(own));
  const HANDLE made = CreateFileW(mark, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
  if (made != INVALID_HANDLE_VALUE)
    CloseHandle(made);
  return TRUE;
}
