// A server's log on a Windows console: coloured there unless NO_COLOR is set, plain in a pipe
// or a file.
#define NOMINMAX // or windows.h makes macros of min and max, and vtr's headers do not compile
#include <windows.h>

#include <chrono>
#include <vtr/io/address.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/windows.hpp>

using namespace vtr;

// The time since Windows started, for the log.
struct steady {
  time::instant now() noexcept {
    return time::instant{
        std::chrono::nanoseconds(std::chrono::steady_clock::now().time_since_epoch()).count()};
  }
};

int main() {
  using log::windows_console::console_out;
  using console = log::console_sink<console_out>;
  steady clock;
  console_out out({.handle = ::GetStdHandle(STD_OUTPUT_HANDLE)}); // without this, standard error
  const log::console_options options = out.console_options(clock.now());
  log::logger<log::config, log::sinks<console>> lg(
      time::clock_ref(clock), log::sinks<console>(console(std::move(out), options)));

  lg.info<log::cat::dhcp, "lease {addr} for {lease_s}s">(
      io::ipv4_address::from_octets(10, 0, 2, 15), 86400u);
  lg.notice<log::cat::ntp, "synchronized, offset {offset}">(time::microseconds(-312));
  lg.warning<log::cat::tls, "handshake failed: alert {alert}">(40u);
  lg.error<log::cat::http, "GET {path} {status}">("/fail", 500u);
  lg.drain_some(8); // hands the lines to the thread that writes them
} // and here that thread writes what it still has
