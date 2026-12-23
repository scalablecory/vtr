// run_in_child (panics.hpp) without fork: the child is this program started again with
// --child=CASE:ENDS, which runs the test case at position CASE from its start. ENDS has one
// item for each child call the parent made before in this case (its kind and code), which
// the child's own calls return without starting anything; the call after the last of
// them is the one the child is for, and it ends there.
//
// Until that call the child repeats the case's earlier steps, so its harness output is off
// (testing.cpp); after it the output is on, as a forked child's would be.
#include "child_windows.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <vtr/testing/panics.hpp>

namespace vtr::testing {
namespace {

// abort()'s exit status in every process of this harness, apart from any exit code a test
// uses: the C runtime's own is 3.
constexpr unsigned aborted_status = 0xE0AB0001;

struct past_end {
  child_end::kind how;
  int code;
};
unsigned current_case = 0;       // the running case's position
std::vector<past_end> past_ends; // of the running case's child calls so far
bool is_child = false;
std::vector<past_end> replayed; // in a child: what its first calls return
std::size_t calls_made = 0;     // in a child: how many calls the case has made

void end_aborted(int) { ::TerminateProcess(::GetCurrentProcess(), aborted_status); }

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
  for (const past_end& one : past_ends)
    line += std::to_wstring(static_cast<int>(one.how)) + L"," + std::to_wstring(one.code) + L";";
  return line;
}

} // namespace

void quiet_failures() noexcept {
  ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
  ::_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
  std::signal(SIGABRT, &end_aborted);
}

void child_case_begins(unsigned position) noexcept {
  current_case = position;
  past_ends.clear();
}

bool parse_child(const char* argument, unsigned* out_position) {
  int used = 0;
  if (std::sscanf(argument, "--child=%u:%n", out_position, &used) != 1 || used == 0)
    return false;
  is_child = true;
  for (const char* rest = argument + used; *rest; rest += used) {
    int how = 0, code = 0;
    if (std::sscanf(rest, "%d,%d;%n", &how, &code, &used) != 2)
      return false;
    replayed.push_back({static_cast<child_end::kind>(how), code});
  }
  return true;
}

bool replaying_child() noexcept { return is_child && calls_made <= replayed.size(); }

child_end run_in_child(void (*call)(void* context), void* context, bool capture) {
  child_end end;
  if (is_child) {
    if (const std::size_t at = calls_made++; at < replayed.size()) {
      end.how = replayed[at].how;
      end.code = replayed[at].code;
      return end;
    }
    call(context);
    exit_child(0);
  }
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
  if (status == aborted_status) {
    end.how = child_end::kind::aborted;
  } else if (status < 0xC0000000) { // above: a crash, an NTSTATUS of severity error
    end.how = child_end::kind::exited;
    end.code = static_cast<int>(status);
  }
  past_ends.push_back({end.how, end.code});
  return end;
}

} // namespace vtr::testing
