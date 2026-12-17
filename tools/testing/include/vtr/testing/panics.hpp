// Whether a call panics, for hosted tests of a contract violation (`VTR_ASSERT`, a
// precondition): the call runs in a forked child with core dumps off (writing one takes
// about a second), and a panic is the child ending on SIGABRT. Hosted only (fork,
// waitpid); a freestanding image tests its panics by the QEMU run's exit status.
#pragma once

#include <csignal>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vtr/testing/testing.hpp>

namespace vtr::testing {

// True when `call()` aborts. `call` runs in the child only; a child that returns from it
// exits 0 through `exit_child`, so a call that does not panic reads false.
template <class F>
bool panics(F call) {
  const pid_t pid = fork();
  if (pid == 0) {
    const rlimit no_core{0, 0};
    setrlimit(RLIMIT_CORE, &no_core);
    call();
    exit_child(0);
  }
  int status = 0;
  waitpid(pid, &status, 0);
  return WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
}

// True when `call()` returns true in a forked child: for a repro that may crash its binary
// (a use-after-free), so the binary's other cases still run. A crash, a panic or a false
// reads false; the child's own CHECKs are not counted, so `call` returns what it saw.
template <class F>
bool holds_in_child(F call) {
  const pid_t pid = fork();
  if (pid == 0) {
    const rlimit no_core{0, 0};
    setrlimit(RLIMIT_CORE, &no_core);
    exit_child(call() ? 0 : 1);
  }
  int status = 0;
  waitpid(pid, &status, 0);
  return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

} // namespace vtr::testing
