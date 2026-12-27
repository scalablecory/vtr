// A server's log: coloured on a terminal, plain in a pipe or a file.
#include <vtr/io/address.hpp>
#include <vtr/log/system.hpp>

using namespace vtr;

int main() {
  log::console_logger lg(log::stream::standard_output); // without this, standard error

  lg.info<log::cat::dhcp, "lease {addr} for {lease_s}s">(
      io::ipv4_address::from_octets(10, 0, 2, 15), 86400u);
  lg.notice<log::cat::ntp, "synchronized, offset {offset}">(time::microseconds(-312));
  lg.warning<log::cat::tls, "handshake failed: alert {alert}">(40u);
  lg.error<log::cat::http, "GET {path} {status}">("/fail", 500u);
} // and here the lines are written, unless lg.flush() did it before
