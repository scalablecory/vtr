// The console output on real consoles (decision 0214), each with a child process of its own,
// this program again: a pseudoconsole, which has no window, and a console whose window is
// hidden, in which text can be selected as a user does.
#include "outputs.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <memory>
#include <vtr/core/panic.hpp>

using namespace vtr;
using namespace vtr::log::testing;
using log::windows_console::console_out;

namespace {
constexpr const char* part_name = "VTR_LOG_WINDOWS_CONSOLE_PART";
constexpr DWORD aborted = 0xE0AB0001; // the harness's status for abort(): child_windows.cpp

// In a child on a console: which part of the test case it plays. Empty in the test itself.
std::string part_here() {
  const char* const part = std::getenv(part_name);
  return part != nullptr ? part : "";
}

std::string this_program() {
  char program[1024];
  ::GetModuleFileNameA(nullptr, program, sizeof program);
  return std::string("\"") + program + "\"";
}

// Starts `line`, with `part` for part_here().
PROCESS_INFORMATION start_part(std::string line, const char* part, STARTUPINFOA& start,
                               DWORD flags) {
  PROCESS_INFORMATION child{};
  ::SetEnvironmentVariableA(part_name, part);
  const BOOL started = ::CreateProcessA(nullptr, line.data(), nullptr, nullptr, FALSE, flags,
                                        nullptr, nullptr, &start, &child);
  ::SetEnvironmentVariableA(part_name, nullptr);
  REQUIRE(started != 0);
  return child;
}

// The status of a process that has to end within `most_ms`; STILL_ACTIVE, and its end, if not.
DWORD status_of(HANDLE process, DWORD most_ms = 8000) {
  DWORD status = STILL_ACTIVE;
  if (::WaitForSingleObject(process, most_ms) == WAIT_TIMEOUT)
    ::TerminateProcess(process, STILL_ACTIVE);
  ::GetExitCodeProcess(process, &status);
  return status;
}

struct console_child {
  DWORD status = STILL_ACTIVE;
  std::string shown; // what the console drew, escape sequences included
};

// This program's case `name` as the only process of a new pseudoconsole, started here and
// ended by finish(), which is called once. Its output is read only with `reads`.
class console_run {
public:
  console_run(const char* name, bool reads, const char* part) {
    REQUIRE(::CreatePseudoConsole({120, 30}, in_.read_end, out_.write_end, 0, &console_) == S_OK);
    out_.close_writer(); // the console has its own
    STARTUPINFOEXA start{};
    start.StartupInfo.cb = sizeof start;
    start.StartupInfo.dwFlags = STARTF_USESTDHANDLES; // none of ours: the console's
    SIZE_T size = 0;
    ::InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    const auto memory = std::make_unique<std::byte[]>(size);
    start.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(memory.get());
    REQUIRE(::InitializeProcThreadAttributeList(start.lpAttributeList, 1, 0, &size) != 0);
    REQUIRE(::UpdateProcThreadAttribute(start.lpAttributeList, 0,
                                        PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, console_,
                                        sizeof(HPCON), nullptr, nullptr) != 0);
    child_ = start_part(this_program() + " \"" + name + "\"", part, start.StartupInfo,
                        EXTENDED_STARTUPINFO_PRESENT);
    ::DeleteProcThreadAttributeList(start.lpAttributeList);
    if (reads)
      from_ = std::make_unique<reader>(out_.read_end);
  }
  console_run(const console_run&) = delete;
  console_run& operator=(const console_run&) = delete;

  console_child finish(DWORD most_ms = 8000) {
    console_child end;
    end.status = status_of(child_.hProcess, most_ms);
    ::CloseHandle(child_.hProcess);
    ::CloseHandle(child_.hThread);
    if (!from_) // or closing the console waits for a reader
      from_ = std::make_unique<reader>(out_.read_end);
    ::ClosePseudoConsole(console_);
    end.shown = from_->finish();
    return end;
  }

private:
  pipe in_, out_;
  HPCON console_ = nullptr;
  PROCESS_INFORMATION child_{};
  std::unique_ptr<reader> from_;
};

console_child run_on_console(const char* name, bool reads, const char* part = "it") {
  return console_run(name, reads, part).finish();
}

unsigned open_handles() {
  DWORD count = 0;
  ::GetProcessHandleCount(::GetCurrentProcess(), &count);
  return count;
}

// Keeps this process on one processor, with this thread behind its others. When it cancels
// the writer's call, the writer then makes its next one before CancelSynchronousIo returns.
void behind_the_writer() {
  // The one it is on, so that several such processes are not all on the same.
  REQUIRE(::SetProcessAffinityMask(::GetCurrentProcess(),
                                   DWORD_PTR{1} << ::GetCurrentProcessorNumber()) != 0);
  REQUIRE(::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL) != 0);
}

// What a child in a console window tells the test, in memory they share.
struct window_child {
  std::atomic<DWORD> process; // its id, set first
  std::atomic<bool> watched;  // the test's: it holds the process, which may end now
  std::atomic<bool> stuck;    // the console took nothing before the end began
};

std::string shared_name(DWORD parent) { return "vtr-log-windows-" + std::to_string(parent); }

// Runs `name` in a new console of the system's own kind with its window hidden: conhost is
// named, or Windows might open a terminal instead, on the user's screen.
DWORD run_in_window(const char* name, const std::string& part) {
  const DWORD self = ::GetCurrentProcessId();
  const HANDLE map = ::CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                          sizeof(window_child), shared_name(self).c_str());
  auto* const seen = static_cast<window_child*>(::MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, 0));
  REQUIRE(seen != nullptr);
  STARTUPINFOA start{};
  start.cb = sizeof start;
  start.dwFlags = STARTF_USESHOWWINDOW;
  start.wShowWindow = SW_HIDE;
  const auto host = start_part("conhost.exe " + this_program() + " \"" + name + "\"",
                               (part + std::to_string(self)).c_str(), start, CREATE_NEW_CONSOLE);
  for (int i = 0; i < 500 && seen->process == 0; ++i)
    ::Sleep(10);
  const HANDLE child = ::OpenProcess(SYNCHRONIZE | PROCESS_QUERY_INFORMATION | PROCESS_TERMINATE,
                                     FALSE, seen->process);
  seen->watched = true;
  const DWORD status = child != nullptr ? status_of(child) : STILL_ACTIVE;
  if (::WaitForSingleObject(host.hProcess, 3000) == WAIT_TIMEOUT)
    ::TerminateProcess(host.hProcess, 1);
  CHECK(seen->stuck);
  ::CloseHandle(child);
  ::CloseHandle(host.hProcess);
  ::CloseHandle(host.hThread);
  ::UnmapViewOfFile(seen);
  ::CloseHandle(map);
  return status;
}

DWORD mode_of_stderr() {
  DWORD mode = 0;
  REQUIRE(::GetConsoleMode(::GetStdHandle(STD_ERROR_HANDLE), &mode) != 0);
  return mode;
}

// Makes this console one that takes no escape sequences until it is asked to.
DWORD without_escapes() {
  ::SetConsoleMode(::GetStdHandle(STD_ERROR_HANDLE),
                   mode_of_stderr() & ~DWORD{ENABLE_VIRTUAL_TERMINAL_PROCESSING});
  return mode_of_stderr();
}

// More than the console and the ring take.
void overfill(console_out& out) {
  for (int i = 0; i < 3000; ++i)
    out.write(numbered(i));
}
} // namespace

TEST_CASE("log-windows console: UTF-8 and colours, with the console's settings given back") {
  if (!part_here().empty()) {
    ::SetConsoleOutputCP(437);
    const DWORD before = without_escapes();
    int wrong = 0;
    {
      console_out out;
      wrong |= out.console_options({}).colors ? 0 : 1;
      ::_putenv_s("NO_COLOR", "1");
      wrong |= out.console_options({}).colors ? 2 : 0;
      wrong |= ::GetConsoleOutputCP() == 437 ? 0 : 4;
      out.write("\x1b[92mgr\xc3\xbc\xc3\x9f\x1b[0m \xe2\x9c\x93 end\n");
    }
    wrong |= mode_of_stderr() == before ? 0 : 8;
    vtr::testing::exit_child(wrong);
  }
  const auto end = run_on_console(
      "log-windows console: UTF-8 and colours, with the console's settings given back", true);
  CHECK_EQ(end.status, 0u);
  CHECK(end.shown.contains("gr\xc3\xbc\xc3\x9f"));
  CHECK(end.shown.contains("\xe2\x9c\x93 end"));
  CHECK(end.shown.contains("\x1b[92m"));
}

TEST_CASE("log-windows console: one that nobody reads holds neither the log nor the end") {
  if (const std::string part = part_here(); !part.empty()) {
    if (part == "behind")
      behind_the_writer();
    {
      const console_out first;
    } // what Windows opens for a first thread is open after this
    without_escapes(); // so the end has a mode to give back
    int wrong = 0;
    const unsigned before = open_handles();
    const ULONGLONG start = ::GetTickCount64();
    {
      console_out out({.end_wait = time::milliseconds(100)});
      overfill(out);
      wrong |= ::GetTickCount64() - start < 2000 ? 0 : 1;
      wrong |= out.dropped_lines() > 0 ? 0 : 2;
    }
    wrong |= ::GetTickCount64() - start < 3000 ? 0 : 4;
    if (part == "alone")
      wrong |= open_handles() == before ? 0 : 8; // the thread has ended
    vtr::testing::exit_child(wrong);
  }
  // Several at once, as a busy machine runs them, and half with the order of the threads that
  // an end which waits for a cancelled writer's next call does not survive.
  std::vector<std::unique_ptr<console_run>> runs;
  for (int i = 0; i < 8; ++i)
    runs.push_back(std::make_unique<console_run>(
        "log-windows console: one that nobody reads holds neither the log nor the end", false,
        i % 2 == 0 ? "behind" : "it"));
  constexpr ULONGLONG most_ms = 20'000; // for all: a hang is for good, a busy machine only slow
  const ULONGLONG start = ::GetTickCount64();
  for (const auto& run : runs) {
    const ULONGLONG spent = std::min(::GetTickCount64() - start, most_ms);
    CHECK_EQ(run->finish(static_cast<DWORD>(most_ms - spent)).status, 0u);
  }
  CHECK_EQ(
      run_on_console("log-windows console: one that nobody reads holds neither the log nor the end",
                     false, "alone")
          .status,
      0u);
}

TEST_CASE("log-windows console: an end that cuts the log short gives the console its mode back") {
  if (const std::string part = part_here(); !part.empty()) {
    if (part == "behind")
      behind_the_writer();
    const DWORD before = without_escapes();
    int wrong = 0;
    {
      console_out out({.end_wait = time::duration{}});
      wrong |= mode_of_stderr() != before ? 0 : 1;
      overfill(out);
    }
    wrong |= mode_of_stderr() == before ? 0 : 2;
    vtr::testing::exit_child(wrong);
  }
  for (const char* const part : {"it", "behind"})
    CHECK_EQ(run_on_console("log-windows console: an end that cuts the log short gives the "
                            "console its mode back",
                            true, part)
                 .status,
             0u);
}

TEST_CASE("log-windows console: a panic on one that nobody reads ends the process") {
  if (!part_here().empty()) {
    console_out out;
    overfill(out);
    ::Sleep(100);
    vtr::panic("last words");
  }
  const auto end = run_on_console(
      "log-windows console: a panic on one that nobody reads ends the process", false);
  CHECK_EQ(end.status, aborted);
}

TEST_CASE("log-windows console: one that nobody reads holds no exit of the program") {
  if (const std::string part = part_here(); !part.empty()) {
    std::atomic<bool> started = false;
    std::atomic<bool> filled = false;
    std::thread other([&started, &filled, exits = part == "another thread exits"] {
      started = true;
      while (!filled)
        ::Sleep(1);
      if (exits)
        std::exit(7);
      ::Sleep(INFINITE);
    });
    while (!started) // a thread that starts once the console is stuck does hold an exit
      ::Sleep(1);
    if (part == "a static output") {
      static console_out out;
      overfill(out);
      ::Sleep(100);
      std::exit(7);
    }
    console_out out;
    overfill(out);
    ::Sleep(100);
    filled = true;
    if (part == "exit")
      std::exit(7);
    if (part == "_Exit")
      std::_Exit(7);
    ::Sleep(INFINITE);
  }
  for (const char* const part : {"exit", "_Exit", "a static output", "another thread exits"})
    CHECK_EQ(
        run_on_console("log-windows console: one that nobody reads holds no exit of the program",
                       false, part)
            .status,
        7u);
}

TEST_CASE("log-windows console: text selected in its window holds no end of the program") {
  if (const std::string part = part_here(); !part.empty()) {
    const auto parent = static_cast<DWORD>(std::strtoul(part.c_str() + 1, nullptr, 10));
    const HANDLE map = ::OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, shared_name(parent).c_str());
    auto* const seen =
        static_cast<window_child*>(::MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, 0));
    ::SetConsoleCtrlHandler(nullptr, FALSE); // whoever ran the tests may ignore Ctrl+C
    seen->process = ::GetCurrentProcessId();
    while (!seen->watched)
      ::Sleep(1);
    const HWND window = ::GetConsoleWindow();
    console_out out;
    out.write("something to select\n");
    ::Sleep(100);
    constexpr WPARAM select_all = 0xFFF5; // of the window's menu
    ::PostMessageA(window, WM_COMMAND, select_all, 0);
    ::Sleep(300);
    overfill(out);
    ::Sleep(300);
    const auto before = out.dropped_lines();
    out.write(numbered(3000)); // as long as those that did not fit
    seen->stuck = out.dropped_lines() == before + 1;
    switch (part[0]) {
    case 'c':
      ::GenerateConsoleCtrlEvent(CTRL_C_EVENT, 0);
      ::Sleep(INFINITE);
      break;
    case 'w':
      ::PostMessageA(window, WM_CLOSE, 0, 0);
      ::Sleep(INFINITE);
      break;
    case 'e':
      std::exit(7);
    default:
      vtr::panic("last words");
    }
  }
  const auto run = [](const char* part) {
    return run_in_window(
        "log-windows console: text selected in its window holds no end of the program", part);
  };
  constexpr DWORD by_ctrl_c = 0xC000013A; // STATUS_CONTROL_C_EXIT, for a closed window too
  CHECK_EQ(run("c"), by_ctrl_c);
  CHECK_EQ(run("w"), by_ctrl_c);
  CHECK_EQ(run("e"), 7u);
  CHECK_EQ(run("p"), aborted);
}
