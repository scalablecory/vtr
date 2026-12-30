#include "windows_calls.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <array>
#include <cstddef>
#include <system_error>
#include <x86intrin.h>

namespace load::windows {
namespace {

[[noreturn]] void raise_last(const char* what) {
  throw std::system_error(static_cast<int>(::GetLastError()), std::system_category(), what);
}

// One word of a command line, as Windows' programs take it apart: a quote, and every backslash
// that stands before one, has a backslash more.
void add_word(std::wstring& line, std::wstring_view word) {
  if (!line.empty())
    line += L' ';
  if (!word.empty() && word.find_first_of(L" \t\"") == std::wstring_view::npos) {
    line += word; // wsl.exe takes no option of its own that has quotes
    return;
  }
  line += L'"';
  std::size_t backslashes = 0;
  for (const wchar_t each : word) {
    if (each == L'"')
      line.append(backslashes + 1, L'\\');
    backslashes = each == L'\\' ? backslashes + 1 : 0;
    line += each;
  }
  line.append(backslashes, L'\\');
  line += L'"';
}

struct pace {
  double ns_each;
  pace() noexcept {
    ::LARGE_INTEGER ticks{};
    ::LARGE_INTEGER from{};
    ::LARGE_INTEGER to{};
    ::QueryPerformanceFrequency(&ticks);
    ::QueryPerformanceCounter(&from);
    const unsigned long long first = __rdtsc();
    ::Sleep(20);
    ::QueryPerformanceCounter(&to);
    const unsigned long long last = __rdtsc();
    ns_each = static_cast<double>(to.QuadPart - from.QuadPart) * 1e9 /
              static_cast<double>(ticks.QuadPart) / static_cast<double>(last - first);
  }
};

} // namespace

void close_handle::operator()(void* handle) const noexcept { ::CloseHandle(handle); }
handle own(void* from_windows) noexcept {
  return handle(from_windows == INVALID_HANDLE_VALUE ? nullptr : from_windows);
}

std::string narrow(std::wstring_view text) {
  const int length = static_cast<int>(text.size());
  const int size =
      ::WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<std::size_t>(size), '\0');
  ::WideCharToMultiByte(CP_UTF8, 0, text.data(), length, out.data(), size, nullptr, nullptr);
  return out;
}

std::wstring wide(std::string_view text) {
  const int length = static_cast<int>(text.size());
  const int size = ::MultiByteToWideChar(CP_UTF8, 0, text.data(), length, nullptr, 0);
  std::wstring out(static_cast<std::size_t>(size), L'\0');
  ::MultiByteToWideChar(CP_UTF8, 0, text.data(), length, out.data(), size);
  return out;
}

std::string program_of(int process) {
  const handle its =
      own(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(process)));
  std::wstring name(32'768, L'\0'); // the longest path that Windows has
  auto size = static_cast<DWORD>(name.size());
  if (!its || !::QueryFullProcessImageNameW(its.get(), 0, name.data(), &size))
    return "";
  return narrow({name.data(), size});
}

script_answer ask_wsl(const std::vector<std::string>& command) {
  SECURITY_ATTRIBUTES inherited{sizeof inherited, nullptr, TRUE};
  HANDLE ends[2]{};
  if (!::CreatePipe(&ends[0], &ends[1], &inherited, 0))
    raise_last("a pipe to WSL");
  const handle from = own(ends[0]);
  handle to = own(ends[1]);
  ::SetHandleInformation(from.get(), HANDLE_FLAG_INHERIT, 0);
  const handle nothing = own(
      ::CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ, &inherited, OPEN_EXISTING, 0, nullptr));
  STARTUPINFOW how{};
  how.cb = sizeof how;
  how.dwFlags = STARTF_USESTDHANDLES;
  how.hStdInput = nothing.get();
  how.hStdOutput = to.get();
  how.hStdError = ::GetStdHandle(STD_ERROR_HANDLE);
  std::wstring line;
  add_word(line, L"wsl.exe");
  add_word(line, L"--exec");
  for (const std::string& each : command)
    add_word(line, wide(each));
  std::array<wchar_t, MAX_PATH> system{};
  ::GetSystemDirectoryW(system.data(), static_cast<UINT>(system.size()));
  const std::wstring program = std::wstring(system.data()) + L"\\wsl.exe";
  PROCESS_INFORMATION started{};
  if (!::CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                        nullptr, system.data(), &how, &started))
    raise_last("wsl.exe");
  const handle process = own(started.hProcess);
  const handle thread = own(started.hThread);
  to.reset(); // the pipe ends when the program has
  script_answer out;
  std::array<char, 1024> part;
  for (DWORD got = 0;
       ::ReadFile(from.get(), part.data(), static_cast<DWORD>(part.size()), &got, nullptr) &&
       got != 0;)
    out.text.append(part.data(), got);
  ::WaitForSingleObject(process.get(), INFINITE);
  DWORD status = 1;
  ::GetExitCodeProcess(process.get(), &status);
  while (!out.text.empty() && out.text.back() == '\n')
    out.text.pop_back();
  out.good = status == 0;
  return out;
}

vtr::time::duration time_of(unsigned long long cycles) noexcept {
  static const pace of_the_clock;
  return vtr::time::nanoseconds(
      static_cast<std::int64_t>(static_cast<double>(cycles) * of_the_clock.ns_each));
}

} // namespace load::windows
