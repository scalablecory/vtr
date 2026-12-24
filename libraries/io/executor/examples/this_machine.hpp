// What an executor needs from the machine it runs on: the time, and a way to sleep.
#pragma once

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vtr/time/time.hpp>

struct this_machine {
  vtr::time::instant now() const noexcept {
    const auto since = std::chrono::steady_clock::now().time_since_epoch();
    return {std::chrono::duration_cast<std::chrono::nanoseconds>(since).count()};
  }

  // Has anything happened? Sockets and files would be looked at here; this one has none.
  bool poll() noexcept { return false; }

  // Every task waits: sleep until the first of them wants to go on.
  void wait(vtr::time::instant until) noexcept {
    if (until == vtr::time::instant::max()) { // no task waits for a time
      std::fputs("every task waits for something that cannot happen\n", stderr);
      std::exit(1);
    }
    std::this_thread::sleep_for(std::chrono::nanoseconds((until - now()).ns));
  }
};
