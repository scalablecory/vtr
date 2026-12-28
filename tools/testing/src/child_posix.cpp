// run_in_child (panics.hpp) by fork: the child is a copy of the test at the call.
#include "child.hpp"

#include <vtr/testing/panics.hpp>

#include <csignal>
#if defined(__linux__)
#include <sys/prctl.h>
#endif
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

namespace vtr::testing {

child_end run_in_child(void (*call)(void* context), void* context, bool capture) {
  child_end end;
  int fds[2] = {-1, -1};
  if (capture && ::pipe(fds) != 0)
    return end;
  const ::pid_t pid = ::fork();
  if (pid == 0) {
    // No core dump of the child's abort. A core_pattern that pipes to a collector
    // (systemd-coredump) ignores a core limit of zero and costs a quarter second a child;
    // a process that is not dumpable is not collected at all.
    const ::rlimit no_core{0, 0};
    ::setrlimit(RLIMIT_CORE, &no_core);
#if defined(__linux__)
    ::prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
#endif
    if (capture) {
      ::dup2(fds[1], 2);
      ::close(fds[0]);
      ::close(fds[1]);
    }
    child_begins();
    call(context);
    exit_child(0);
  }
  if (capture) {
    ::close(fds[1]);
    char buf[256];
    for (::ssize_t n; (n = ::read(fds[0], buf, sizeof buf)) > 0;)
      end.text.append(buf, static_cast<std::size_t>(n));
    ::close(fds[0]);
  }
  int status = 0;
  if (pid < 0 || ::waitpid(pid, &status, 0) != pid)
    return end;
  if (WIFEXITED(status)) {
    end.how = child_end::kind::exited;
    end.code = WEXITSTATUS(status);
  } else if (WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT) {
    end.how = child_end::kind::aborted;
  }
  return end;
}

void limit_child(unsigned seconds) noexcept { ::alarm(seconds); }

} // namespace vtr::testing
