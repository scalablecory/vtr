#include "system.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <ctime>

#include <linux/sock_diag.h>
#include <sched.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>

namespace load {

std::size_t processors() noexcept {
  ::cpu_set_t mine;
  CPU_ZERO(&mine);
  // A computer with more than a cpu_set_t holds is refused: count it as one.
  if (::sched_getaffinity(0, sizeof mine, &mine) != 0)
    return 1;
  return static_cast<std::size_t>(std::max(1, CPU_COUNT(&mine)));
}

most_connections make_room() noexcept {
  constexpr std::size_t for_the_rest = 256; // each thread's ring, the standard streams
  std::size_t files = 1024;
  ::rlimit limit{};
  if (::getrlimit(RLIMIT_NOFILE, &limit) == 0) {
    ::rlimit raised = limit;
    raised.rlim_cur = limit.rlim_max;
    if (::setrlimit(RLIMIT_NOFILE, &raised) == 0)
      limit = raised;
    files = limit.rlim_cur == RLIM_INFINITY ? std::size_t{1} << 30 : limit.rlim_cur;
  }
  // What the kernel gives when it does not say another.
  unsigned first = 32768;
  unsigned last = 60999;
  if (std::FILE* const range = std::fopen("/proc/sys/net/ipv4/ip_local_port_range", "re")) {
    unsigned a = 0;
    unsigned b = 0;
    // NOLINTNEXTLINE(cert-err34-c): two numbers that the kernel wrote
    if (std::fscanf(range, "%u %u", &a, &b) == 2 && b >= a) {
      first = a;
      last = b;
    }
    std::fclose(range);
  }
  return {files > for_the_rest ? files - for_the_rest : 1, last - first + 1};
}

thread_use thread_until_now() {
  ::timespec now{};
  ::clock_gettime(CLOCK_THREAD_CPUTIME_ID, &now);
  thread_use out{vtr::time::seconds(now.tv_sec) + vtr::time::nanoseconds(now.tv_nsec), {}};
  if (std::FILE* const file = std::fopen("/proc/thread-self/schedstat", "re")) {
    long long computed = 0;
    long long waited = 0;
    // NOLINTNEXTLINE(cert-err34-c): two numbers that the kernel wrote
    if (std::fscanf(file, "%lld %lld", &computed, &waited) == 2)
      out.in_line = vtr::time::nanoseconds(waited);
    std::fclose(file);
  }
  return out;
}

void wake_on_time() noexcept { (void)::prctl(PR_SET_TIMERSLACK, 1UL, 0UL, 0UL, 0UL); }

std::vector<vtr::time::duration> time_for_devices() { return {}; }

void hold_more(std::intptr_t socket) noexcept {
  constexpr int bytes = 4 << 20;
  (void)::setsockopt(static_cast<int>(socket), SOL_SOCKET, SO_RCVBUF, &bytes, sizeof bytes);
}

std::uint64_t dropped_by(std::intptr_t socket) noexcept {
  std::array<std::uint32_t, SK_MEMINFO_VARS> counts{};
  ::socklen_t size = sizeof counts;
  if (::getsockopt(static_cast<int>(socket), SOL_SOCKET, SO_MEMINFO, counts.data(), &size) != 0)
    return 0;
  return counts[SK_MEMINFO_DROPS];
}

} // namespace load
