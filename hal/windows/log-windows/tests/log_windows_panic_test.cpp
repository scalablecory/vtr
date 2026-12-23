// A panic in a process that logs through the console output, each in a child process: over
// pipes in place of the console, and on a real one, a pseudoconsole (decision 0214).
#include "outputs.hpp"

#include <atomic>
#include <cstdlib>
#include <memory>
#include <vtr/core/panic.hpp>
#include <vtr/testing/panics.hpp>

using namespace vtr;
using namespace vtr::log::testing;
using log::windows_console::console_out;
using vtr::testing::panics;
using vtr::testing::panics_with;

namespace {
// Standard error, `ms` for each write.
template <int ms>
std::size_t slow_write(void* handle, const char* bytes, std::size_t size) noexcept {
  ::Sleep(ms);
  DWORD written = 0;
  ::WriteFile(handle, bytes, static_cast<DWORD>(size), &written, nullptr);
  return written;
}
std::size_t discard(void*, const char*, std::size_t size) noexcept { return size; }
std::size_t panicking_write(void*, const char*, std::size_t) noexcept {
  vtr::panic("in the writer");
}

// Longer than what a full pipe has left once a write that waited on it is canceled.
constexpr const char* long_words =
    "last words ........................................................................"
    "..................................................................................."
    "...................................................................................";

// Runs `call`, which panics, in a child, and gives the milliseconds it took.
template <class F>
ULONGLONG time_of_panic(F call) {
  const ULONGLONG start = ::GetTickCount64();
  CHECK(panics(call));
  return ::GetTickCount64() - start;
}
} // namespace

TEST_CASE("log-windows panic: the log's last lines come before the panic's message") {
  const auto [ended, text] = panics_with([] {
    console_out out;
    for (int i = 0; i < 200; ++i)
      out.write(numbered(i));
    vtr::panic("last words");
  });
  CHECK(ended);
  const auto lines = lines_of(text);
  REQUIRE(lines.size() == 201u);
  CHECK(lines[199].starts_with("line 000199 "));
  CHECK(lines[200].starts_with("vtr panic: last words ("));
}

TEST_CASE("log-windows panic: with a stuck standard error the process ends, unprinted") {
  const ULONGLONG took = time_of_panic([] {
    pipe unread;
    redirect_stderr(unread.write_end);
    console_out out;
    for (int i = 0; i < 2000; ++i)
      out.write(numbered(i));
    ::Sleep(100);
    vtr::panic(long_words);
  });
  CHECK(took < 3000); // not by the writer thread's limit on a stuck print
}

TEST_CASE("log-windows panic: a console slow but moving gets every line and the message") {
  const auto [ended, text] = panics_with([] {
    console_out out({.write = &slow_write<100>});
    for (int i = 0; i < 120; ++i) // about 8 writes
      out.write(numbered(i));
    vtr::panic("last words");
  });
  CHECK(ended);
  const auto lines = lines_of(text);
  REQUIRE(lines.size() == 121u);
  CHECK(lines[120].starts_with("vtr panic: last words ("));
}

TEST_CASE("log-windows panic: a console that moves too long gets the message without the rest") {
  std::string text;
  const ULONGLONG start = ::GetTickCount64();
  {
    auto [ended, said] = panics_with([] {
      console_out out({.write = &slow_write<100>});
      for (int i = 0; i < 900; ++i) // about 60 writes, 6 s
        out.write(numbered(i));
      vtr::panic("last words");
    });
    CHECK(ended);
    text = std::move(said);
  }
  const ULONGLONG took = ::GetTickCount64() - start;
  CHECK(took >= 1900);
  CHECK(took < 4000);
  const auto lines = lines_of(text);
  REQUIRE(!lines.empty());
  CHECK(lines.size() < 600);
  CHECK(lines.back().starts_with("vtr panic: last words ("));
}

TEST_CASE("log-windows panic: a console that sticks after the check is given five seconds") {
  const ULONGLONG took = time_of_panic([] {
    pipe unread;
    redirect_stderr(unread.write_end);
    console_out out({.write = &discard}); // finds nothing wrong
    out.write("fine\n");
    DWORD mode = PIPE_NOWAIT, written = 0;
    ::SetNamedPipeHandleState(unread.write_end, &mode, nullptr, nullptr);
    while (::WriteFile(unread.write_end, "x", 1, &written, nullptr) != 0 && written == 1) {
    }
    mode = PIPE_WAIT;
    ::SetNamedPipeHandleState(unread.write_end, &mode, nullptr, nullptr);
    vtr::panic("last words");
  });
  CHECK(took >= 4900);
  CHECK(took < 8000);
}

TEST_CASE("log-windows panic: on the writer thread it ends the process at once, unprinted") {
  for (const bool to_stderr : {true, false}) {
    const ULONGLONG start = ::GetTickCount64();
    const auto [ended, text] = panics_with([to_stderr] {
      const pipe other;
      console_out out({.handle = to_stderr ? nullptr : other.write_end, .write = &panicking_write});
      out.write("one\n");
      ::Sleep(10'000);
      vtr::testing::exit_child(0);
    });
    CHECK(ended);
    CHECK_EQ(text, std::string());
    CHECK(::GetTickCount64() - start < 3000);
  }
}

TEST_CASE("log-windows panic: it needs no memory from the heap") {
  const auto [ended, text] = panics_with([] {
    console_out out;
    std::atomic<bool> held = false;
    std::thread other([&held] {
      ::HeapLock(::GetProcessHeap()); // for good: an allocation now never returns
      held = true;
      ::Sleep(INFINITE);
    });
    for (int i = 0; i < 100; ++i)
      out.write("one more line before the lock is taken or after it\n");
    while (!held) {
    }
    out.write("the last line\n");
    vtr::panic("last words");
  });
  CHECK(ended);
  CHECK(text.contains("the last line\nvtr panic: last words ("));
}

TEST_CASE("log-windows panic: two threads that panic at once end the process") {
  for (const bool stuck : {false, true}) {
    const auto both = [stuck] {
      pipe unread;
      if (stuck)
        redirect_stderr(unread.write_end);
      console_out out;
      for (int i = 0; i < 2000; ++i)
        out.write(numbered(i));
      std::atomic<int> ready = 0;
      const auto panic_together = [&ready] {
        ++ready;
        while (ready != 2) {
        }
        vtr::panic("last words");
      };
      std::thread other(panic_together);
      panic_together();
    };
    const ULONGLONG start = ::GetTickCount64();
    const auto [ended, text] = panics_with(both);
    CHECK(ended);
    CHECK(::GetTickCount64() - start < 4000);
    CHECK_EQ(text.contains("vtr panic: last words ("), !stuck);
  }
}

TEST_CASE("log-windows panic: a log stuck on another output does not silence it") {
  const auto [ended, text] = panics_with([] {
    pipe unread;
    console_out out({.handle = unread.write_end});
    for (int i = 0; i < 2000; ++i)
      out.write(numbered(i));
    ::Sleep(100);
    vtr::panic("last words");
  });
  CHECK(ended);
  CHECK(text.contains("vtr panic: last words ("));
}

TEST_CASE("log-windows panic: a log on standard output, stuck with standard error, ends too") {
  const ULONGLONG took = time_of_panic([] {
    // Without the writer's watch the print never ends: then this ends it, too late.
    std::thread([] {
      ::Sleep(9000);
      ::TerminateProcess(::GetCurrentProcess(), 1);
    }).detach();
    pipe unread; // one console behind both
    HANDLE second = nullptr;
    REQUIRE(::DuplicateHandle(::GetCurrentProcess(), unread.write_end, ::GetCurrentProcess(),
                              &second, 0, FALSE, DUPLICATE_SAME_ACCESS) != 0);
    redirect_stderr(second);
    console_out out({.handle = unread.write_end});
    for (int i = 0; i < 2000; ++i)
      out.write(numbered(i));
    ::Sleep(100);
    vtr::panic(long_words); // printed, for all the log knows
  });
  CHECK(took < 8000);
}

TEST_CASE("log-windows panic: after the output's end a panic prints as before") {
  const auto [ended, text] = panics_with([] {
    {
      const console_out out;
    }
    vtr::panic("last words");
  });
  CHECK(ended);
  CHECK(text.starts_with("vtr panic: last words ("));
}

// --- a real console -------------------------------------------------------------------------

namespace {
constexpr const char* on_console = "VTR_LOG_WINDOWS_ON_CONSOLE";
bool is_on_console() { return std::getenv(on_console) != nullptr; }

struct console_child {
  DWORD status = STILL_ACTIVE; // still running after the limit
  std::string shown;           // what the console drew, escape sequences included
};

// Runs this program's case `name` again as the only process of a new pseudoconsole, which
// opens no window. Its output is read only with `reads`.
console_child run_on_console(const char* name, bool reads) {
  pipe in, out;
  HPCON console = nullptr;
  REQUIRE(::CreatePseudoConsole({120, 30}, in.read_end, out.write_end, 0, &console) == S_OK);
  out.close_writer(); // the console has its own
  STARTUPINFOEXA start{};
  start.StartupInfo.cb = sizeof start;
  start.StartupInfo.dwFlags = STARTF_USESTDHANDLES; // none of ours: the console's
  SIZE_T size = 0;
  ::InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
  const auto memory = std::make_unique<std::byte[]>(size);
  start.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(memory.get());
  REQUIRE(::InitializeProcThreadAttributeList(start.lpAttributeList, 1, 0, &size) != 0);
  REQUIRE(::UpdateProcThreadAttribute(start.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                      console, sizeof(HPCON), nullptr, nullptr) != 0);
  char program[1024];
  ::GetModuleFileNameA(nullptr, program, sizeof program);
  std::string line = std::string("\"") + program + "\" \"" + name + "\"";
  ::SetEnvironmentVariableA(on_console, "1");
  PROCESS_INFORMATION child{};
  const BOOL started =
      ::CreateProcessA(program, line.data(), nullptr, nullptr, FALSE, EXTENDED_STARTUPINFO_PRESENT,
                       nullptr, nullptr, &start.StartupInfo, &child);
  ::SetEnvironmentVariableA(on_console, nullptr);
  REQUIRE(started != 0);
  std::unique_ptr<reader> from;
  if (reads)
    from = std::make_unique<reader>(out.read_end);
  console_child end;
  if (::WaitForSingleObject(child.hProcess, 8000) == WAIT_TIMEOUT)
    ::TerminateProcess(child.hProcess, STILL_ACTIVE);
  ::GetExitCodeProcess(child.hProcess, &end.status);
  ::CloseHandle(child.hProcess);
  ::CloseHandle(child.hThread);
  if (!reads) // or closing the console waits for a reader
    from = std::make_unique<reader>(out.read_end);
  ::ClosePseudoConsole(console);
  ::DeleteProcThreadAttributeList(start.lpAttributeList);
  end.shown = from->finish();
  return end;
}

DWORD mode_of_stderr() {
  DWORD mode = 0;
  REQUIRE(::GetConsoleMode(::GetStdHandle(STD_ERROR_HANDLE), &mode) != 0);
  return mode;
}
} // namespace

TEST_CASE("log-windows console: UTF-8 and colours, with the console's settings given back") {
  if (is_on_console()) {
    const HANDLE console = ::GetStdHandle(STD_ERROR_HANDLE);
    ::SetConsoleOutputCP(437);
    ::SetConsoleMode(console, mode_of_stderr() & ~DWORD{ENABLE_VIRTUAL_TERMINAL_PROCESSING});
    const DWORD before = mode_of_stderr();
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
  if (is_on_console()) {
    int wrong = 0;
    const ULONGLONG start = ::GetTickCount64();
    {
      console_out out({.end_wait = time::milliseconds(100)});
      for (int i = 0; i < 3000; ++i)
        out.write(numbered(i));
      wrong |= ::GetTickCount64() - start < 2000 ? 0 : 1;
      wrong |= out.dropped_lines() > 0 ? 0 : 2;
    }
    wrong |= ::GetTickCount64() - start < 3000 ? 0 : 4;
    vtr::testing::exit_child(wrong);
  }
  const auto end = run_on_console(
      "log-windows console: one that nobody reads holds neither the log nor the end", false);
  CHECK_EQ(end.status, 0u);
}

TEST_CASE("log-windows console: a panic on one that nobody reads ends the process") {
  if (is_on_console()) {
    console_out out;
    for (int i = 0; i < 3000; ++i)
      out.write(numbered(i));
    ::Sleep(100);
    vtr::panic("last words");
  }
  const auto end = run_on_console(
      "log-windows console: a panic on one that nobody reads ends the process", false);
  CHECK_EQ(end.status, 0xE0AB0001u); // the harness's status for abort(): child_windows.cpp
}
