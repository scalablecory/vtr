#include "windows_calls.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <array>
#include <cstddef>
#include <system_error>
#include <utility>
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
// Measured when the program begins: the first who asks may be the thread that makes the load.
const pace of_the_clock;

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

namespace {

SECURITY_ATTRIBUTES inherited{sizeof inherited, nullptr, TRUE};

// A pipe between us and a program that is started next, which gets `theirs` alone.
struct pipe_ends {
  handle ours;
  handle theirs;
};
pipe_ends make_pipe(bool we_read) {
  HANDLE ends[2]{};
  if (!::CreatePipe(&ends[0], &ends[1], &inherited, 0))
    raise_last("a pipe to WSL");
  pipe_ends out{own(ends[we_read ? 0 : 1]), own(ends[we_read ? 1 : 0])};
  ::SetHandleInformation(out.ours.get(), HANDLE_FLAG_INHERIT, 0);
  return out;
}

// Runs a program of WSL, and returns its process here.
handle start_in_wsl(const std::vector<std::string>& command, HANDLE input, HANDLE output) {
  STARTUPINFOW how{};
  how.cb = sizeof how;
  how.dwFlags = STARTF_USESTDHANDLES;
  how.hStdInput = input;
  how.hStdOutput = output;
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
  (void)own(started.hThread);
  return own(started.hProcess);
}

// Adds what comes next. False when the other end is closed.
bool read_more(const handle& from, std::string& out) {
  std::array<char, 4096> part;
  DWORD got = 0;
  if (!::ReadFile(from.get(), part.data(), static_cast<DWORD>(part.size()), &got, nullptr))
    return false;
  out.append(part.data(), got);
  return got != 0;
}

} // namespace

wsl_script::wsl_script(const std::vector<std::string>& command) {
  pipe_ends input = make_pipe(false);
  pipe_ends output = make_pipe(true);
  (void)start_in_wsl(command, input.theirs.get(), output.theirs.get());
  to_ = std::move(input.ours);
  from_ = std::move(output.ours);
  output.theirs.reset(); // the pipe ends when the script has
  std::string line;
  ready_ = read_line(line) && line == "ready";
}

bool wsl_script::read_line(std::string& line) {
  std::size_t end = 0;
  while ((end = rest_.find('\n')) == std::string::npos)
    if (!read_more(from_, rest_))
      return false;
  line = rest_.substr(0, end);
  rest_.erase(0, end + 1);
  return true;
}

std::optional<std::string> wsl_script::ask() {
  DWORD written = 0;
  if (!::WriteFile(to_.get(), "\n", 1, &written, nullptr))
    return std::nullopt;
  std::string out;
  for (std::string line; read_line(line) && line != "gone"; out += line + '\n')
    if (line == "end")
      return out;
  return std::nullopt;
}

script_answer ask_wsl(const std::vector<std::string>& command) {
  const handle nothing = own(
      ::CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ, &inherited, OPEN_EXISTING, 0, nullptr));
  pipe_ends output = make_pipe(true);
  const handle process = start_in_wsl(command, nothing.get(), output.theirs.get());
  output.theirs.reset(); // the pipe ends when the program has
  script_answer out;
  while (read_more(output.ours, out.text)) {
  }
  ::WaitForSingleObject(process.get(), INFINITE);
  DWORD status = 1;
  ::GetExitCodeProcess(process.get(), &status);
  while (!out.text.empty() && out.text.back() == '\n')
    out.text.pop_back();
  out.good = status == 0;
  return out;
}

vtr::time::duration time_of(unsigned long long cycles) noexcept {
  return vtr::time::nanoseconds(
      static_cast<std::int64_t>(static_cast<double>(cycles) * of_the_clock.ns_each));
}

} // namespace load::windows
