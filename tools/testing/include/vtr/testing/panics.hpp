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

} // namespace vtr::testing
