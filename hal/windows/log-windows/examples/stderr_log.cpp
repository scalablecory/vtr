// The log on a Windows process's console: coloured unless NO_COLOR is set, plain when
// standard error is a pipe or a file. Runs as log_windows_example_runs.
#include <chrono>
#include <vtr/io/address.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/windows.hpp>

namespace {
// The steady clock as the logger's.
struct monotonic {
  vtr::time::instant now() noexcept {
    return vtr::time::instant{
        std::chrono::nanoseconds(std::chrono::steady_clock::now().time_since_epoch()).count()};
  }
};
} // namespace

int main() {
  using namespace vtr;
  using log::windows_console::console_out;
  using console = log::console_sink<console_out>;
  monotonic clock;
  console_out out;
  const log::console_options options = out.console_options(clock.now());
  log::logger<log::config, log::sinks<console>> lg(
      time::clock_ref(clock), log::sinks<console>(console(std::move(out), options)));
  lg.info<log::cat::dhcp, "lease {addr} for {lease_s}s">(
      io::ipv4_address::from_octets(10, 0, 2, 15), 86400u);
  lg.notice<log::cat::ntp, "synchronized, offset {offset}">(time::microseconds(-312));
  lg.warning<log::cat::tls, "handshake failed: alert {alert}">(40u);
  lg.error<log::cat::http, "GET {path} {status}">("/fail", 500u);
  lg.drain_some(8);
  return lg.sinks().get<0>().out().dropped_lines() == 0 ? 0 : 1;
}
