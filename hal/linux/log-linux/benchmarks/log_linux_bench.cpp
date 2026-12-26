// What a console line costs on Linux: formatting a record and one write(2) of it, to
// /dev/null (the system call without a terminal's cost).
#include <cstdint>
#include <fcntl.h>
#include <unistd.h>
#include <vtr/bench/bench.hpp>
#include <vtr/log/linux.hpp>
#include <vtr/log/logger.hpp>

namespace {
struct bench_clock {
  std::int64_t ns = 0;
  vtr::time::instant now() noexcept { return vtr::time::instant{++ns}; }
};
using console = vtr::log::console_sink<vtr::log::linux_stderr::fd_out>;
} // namespace

BENCHMARK("log-linux: a record's console line written to /dev/null", n) {
  static bench_clock clock;
  static const int fd = ::open("/dev/null", O_WRONLY | O_CLOEXEC);
  static vtr::log::logger<vtr::log::config, vtr::log::sinks<console>> lg(
      vtr::time::clock_ref(clock),
      vtr::log::sinks<console>(
          console(vtr::log::linux_stderr::fd_out(fd), {.colors = true, .uptime_origin = {}})));
  for (std::uint64_t i = 0; i < n; ++i) {
    lg.info<vtr::log::cat::http, "GET {path} {status}">("/items/42", 200u);
    lg.drain_some(1);
  }
}

// A pipe's write holds SIGPIPE back. The read that keeps the pipe empty is counted, too.
BENCHMARK("log-linux: a record's console line through a pipe, written and read", n) {
  static bench_clock clock;
  static int ends[2] = {-1, -1};
  if (ends[0] < 0 && ::pipe(ends) != 0)
    return;
  static vtr::log::logger<vtr::log::config, vtr::log::sinks<console>> lg(
      vtr::time::clock_ref(clock),
      vtr::log::sinks<console>(
          console(vtr::log::linux_stderr::fd_out(ends[1]), {.colors = true, .uptime_origin = {}})));
  char line[512];
  for (std::uint64_t i = 0; i < n; ++i) {
    lg.info<vtr::log::cat::http, "GET {path} {status}">("/items/42", 200u);
    lg.drain_some(1);
    vtr::bench::do_not_optimize(::read(ends[0], line, sizeof line));
  }
}

VTR_BENCH_MAIN
