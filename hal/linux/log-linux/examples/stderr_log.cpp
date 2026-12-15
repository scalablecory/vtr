// The log on a Linux process's stderr: coloured on a terminal unless NO_COLOR is set,
// plain when stderr is a pipe or a file. Runs as log_linux_example_runs.
#include <ctime>
#include <vtr/io/address.hpp>
#include <vtr/log/linux.hpp>
#include <vtr/log/logger.hpp>

namespace {
// CLOCK_MONOTONIC as the logger's clock.
struct monotonic {
  vtr::time::instant now() noexcept {
    timespec ts{};
    ::clock_gettime(CLOCK_MONOTONIC, &ts);
    return vtr::time::instant{ts.tv_sec * 1'000'000'000 + ts.tv_nsec};
  }
};
} // namespace

int main() {
  using namespace vtr;
  namespace lx = log::linux_stderr;
  using console = log::console_sink<lx::fd_out>;
  monotonic clock;
  log::logger<log::config, log::sinks<console>> lg(
      time::clock_ref(clock),
      log::sinks<console>(console(lx::fd_out{}, lx::stderr_options(clock.now()))));
  lg.info<log::cat::dhcp, "lease {addr} for {lease_s}s">(
      io::ipv4_address::from_octets(10, 0, 2, 15), 86400u);
  lg.notice<log::cat::ntp, "synchronized, offset {offset}">(time::microseconds(-312));
  lg.warning<log::cat::tls, "handshake failed: alert {alert}">(40u);
  lg.error<log::cat::http, "GET {path} {status}">("/fail", 500u);
  lg.drain_some(8);
  return lg.sinks().get<0>().out().failures() == 0 ? 0 : 1;
}
