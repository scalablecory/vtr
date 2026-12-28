// run_in_child (panics.hpp) without fork: the child is this program started again with
// --child=CASE:CALLS, which runs the test case at position CASE from its start. CALLS has
// one item for each child call the parent made in this case: where in the program the
// called function is, and how the call ended. The child's own calls return those ends
// without starting anything, but for the last, which is the one the child is for: it makes
// that call and ends there.
//
// A child that gets there by other steps than its parent (another function called, none, a
// panic or a crash before it) proves nothing about the call. It ends with a status of its
// own, on which the parent fails the whole program: `false` could be what a test expects.
//
// Until that call the child repeats the case's earlier steps, so its harness output is off
// (testing.cpp); after it the output is on, as a forked child's would be.
#include "child_windows.hpp"
#include "child.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <thread>
#include <typeinfo>
#include <vector>
#include <vtr/testing/panics.hpp>

namespace vtr::testing {
namespace {

// abort()'s exit status in every process of this harness, apart from any exit code a test
// uses: the C runtime's own is 3.
constexpr unsigned aborted_status = 0xE0AB0001;
// A child's that did not reach its call by its parent's steps.
constexpr unsigned out_of_step_status = 0xE0AB0002;

struct child_call {
  std::ptrdiff_t function; // its distance from the program's start, the same in every process
  child_end::kind how;
  int code;
};
unsigned current_case = 0;     // the running case's position
std::vector<child_call> calls; // the running case's so far; in a child, its parent's
bool is_child = false;
std::size_t calls_made = 0; // in a child: how many calls the case has made

std::ptrdiff_t place_of(void (*function)(void*)) {
  return reinterpret_cast<std::intptr_t>(function) -
         reinterpret_cast<std::intptr_t>(::GetModuleHandleW(nullptr));
}

// Names the exception this thread holds, if any. One that nothing catches, or that leaves a
// noexcept function, ends in abort(), and Microsoft's runtime does not say which it was.
void name_exception() noexcept {
  const std::exception_ptr held = std::current_exception();
  if (!held)
    return;
  try {
    std::rethrow_exception(held);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "aborted with an exception: %s: %s\n", typeid(e).name(), e.what());
  } catch (...) {
    std::fputs("aborted with an exception that is not a std::exception\n", stderr);
  }
}

void end_aborted(int) {
  name_exception();
  if (replaying_child())
    end_out_of_step("panicked before the call this child was started for");
  ::TerminateProcess(::GetCurrentProcess(), aborted_status);
}
LONG WINAPI end_crashed(EXCEPTION_POINTERS*) {
  if (replaying_child())
    end_out_of_step("crashed before the call this child was started for");
  return EXCEPTION_CONTINUE_SEARCH;
}

// Puts this process, and with it every child it starts from now on, in a job that ends its
// processes when its last handle closes. This process holds the only one, never closed: a
// child that hangs ends with a test that is killed at its timeout.
void end_children_with_this() {
  static const bool joined = [] {
    const HANDLE job = ::CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    return job &&
           ::SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits,
                                     sizeof limits) &&
           ::AssignProcessToJobObject(job, ::GetCurrentProcess());
  }();
  if (!joined)
    std::fputs("the test's child processes may outlive it: no job object\n", stderr);
}

std::wstring program_path() {
  std::wstring path(MAX_PATH, L'\0');
  for (;;) {
    const DWORD size = ::GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (size < path.size()) {
      path.resize(size);
      return path;
    }
    path.resize(path.size() * 2);
  }
}

std::wstring child_command(const std::wstring& program) {
  std::wstring line = L"\"" + program + L"\" --child=" + std::to_wstring(current_case) + L":";
  for (const child_call& one : calls)
    line += std::to_wstring(one.function) + L"," + std::to_wstring(static_cast<int>(one.how)) +
            L"," + std::to_wstring(one.code) + L";";
  return line;
}

} // namespace

[[noreturn]] void end_out_of_step(const char* what) noexcept {
  std::fprintf(stderr, "the test case, run again in a child process, %s (panics.hpp)\n", what);
  ::TerminateProcess(::GetCurrentProcess(), out_of_step_status);
  __builtin_unreachable();
}

void quiet_failures() noexcept {
  ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
  ::_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
  std::signal(SIGABRT, &end_aborted);
}

void child_case_begins(unsigned position) noexcept {
  current_case = position;
  calls.clear();
}

bool parse_child(const char* argument, unsigned* out_position) {
  int used = 0;
  if (std::sscanf(argument, "--child=%u:%n", out_position, &used) != 1 || used == 0)
    return false;
  is_child = true;
  for (const char* rest = argument + used; *rest; rest += used) {
    long long function = 0;
    int how = 0, code = 0;
    if (std::sscanf(rest, "%lld,%d,%d;%n", &function, &how, &code, &used) != 3)
      return false;
    calls.push_back(
        {static_cast<std::ptrdiff_t>(function), static_cast<child_end::kind>(how), code});
  }
  ::SetUnhandledExceptionFilter(&end_crashed);
  return !calls.empty();
}

bool replaying_child() noexcept { return is_child && calls_made < calls.size(); }

void limit_child(unsigned seconds) noexcept {
  std::thread([seconds] {
    ::Sleep(seconds * 1000);
    constexpr UINT io_timeout = 0xC00000B5; // STATUS_IO_TIMEOUT: a crash to the parent
    ::TerminateProcess(::GetCurrentProcess(), io_timeout);
  }).detach();
}

child_end run_in_child(void (*call)(void* context), void* context, bool capture) {
  child_end end;
  if (is_child) {
    if (calls_made == calls.size())
      end_out_of_step("made a child call of its own, which cannot be repeated here");
    const child_call& expected = calls[calls_made]; // the last one does not return
    if (expected.function != place_of(call))
      end_out_of_step("made another child call than the first time");
    if (++calls_made < calls.size()) {
      end.how = expected.how;
      end.code = expected.code;
      return end;
    }
    child_begins();
    call(context);
    exit_child(0);
  }
  calls.push_back({place_of(call), end.how, end.code});
  end_children_with_this();
  SECURITY_ATTRIBUTES inherited{sizeof inherited, nullptr, TRUE};
  HANDLE reader = nullptr, writer = nullptr;
  if (capture && (!::CreatePipe(&reader, &writer, &inherited, 0) ||
                  !::SetHandleInformation(reader, HANDLE_FLAG_INHERIT, 0)))
    return end;
  STARTUPINFOW start{};
  start.cb = sizeof start;
  start.dwFlags = STARTF_USESTDHANDLES;
  start.hStdInput = ::GetStdHandle(STD_INPUT_HANDLE);
  start.hStdOutput = ::GetStdHandle(STD_OUTPUT_HANDLE);
  start.hStdError = capture ? writer : ::GetStdHandle(STD_ERROR_HANDLE);
  const std::wstring program = program_path();
  std::wstring line = child_command(program);
  if (constexpr std::size_t longest = 32'766; line.size() > longest) { // CreateProcessW's limit
    std::fprintf(stderr,
                 "%zu child calls in one test case: their ends do not fit on a command line "
                 "(panics.hpp); this test program ends here\n",
                 calls.size());
    exit_child(1);
  }
  PROCESS_INFORMATION child{};
  const BOOL started = ::CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE, 0,
                                        nullptr, nullptr, &start, &child);
  if (writer)
    ::CloseHandle(writer); // the child's own is then the last: its end ends the reads
  if (reader) {
    char buf[256];
    for (DWORD n = 0; started && ::ReadFile(reader, buf, sizeof buf, &n, nullptr) && n > 0;)
      end.text.append(buf, n);
    ::CloseHandle(reader);
  }
  if (!started) {
    std::fprintf(stderr, "cannot start the test's child process: error %lu\n", ::GetLastError());
    return end;
  }
  ::WaitForSingleObject(child.hProcess, INFINITE);
  DWORD status = 0;
  ::GetExitCodeProcess(child.hProcess, &status);
  ::CloseHandle(child.hProcess);
  ::CloseHandle(child.hThread);
  if (status == out_of_step_status) {
    std::fprintf(stderr, "%sthe child call says nothing: this test program ends here\n",
                 end.text.c_str());
    exit_child(1);
  } else if (status == aborted_status) {
    end.how = child_end::kind::aborted;
  } else if (status < 0xC0000000) { // above: a crash, an NTSTATUS of severity error
    end.how = child_end::kind::exited;
    end.code = static_cast<int>(status);
  }
  calls.back().how = end.how;
  calls.back().code = end.code;
  return end;
}

} // namespace vtr::testing
