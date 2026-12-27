// Tells whether somebody listens at a name and a port: dns_windows_knock HOST PORT. Without a
// name it opens a door at this PC, and knocks there.
#include <cstdio>
#include <cstdlib>
#include <vtr/core/failure.hpp>
#include <vtr/core/output.hpp>
#include <vtr/dns/connect.hpp>
#include <vtr/dns/system_resolver.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/random/system.hpp>

namespace dns = vtr::dns;
namespace io = vtr::io;
namespace iocp = vtr::iocp;

// guide: knock
vtr::task<void> knock(iocp::port& port, vtr::exec::executor& loop, dns::system_resolver& names,
                      const char* host, std::uint16_t at) {
  // Sockets that reach IPv4 and IPv6 alike.
  io::legacy_stream_source streams(iocp::tcp6_stream_source{&port});
  dns::connector connector(names, streams, loop);

  const auto made = co_await connector.connect(host, at, {});
  if (made.status == dns::connect_status::connected)
    std::printf("somebody listens at %s\n", io::text(made.peer.address()).c_str());
  else
    std::printf("%s\n", describe(made.status));
}
// guide: end

int main(int argc, char** argv) try {
  iocp::port port;
  iocp::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::random::system_source chance;
  dns::system_resolver names(port, loop, chance);
  if (argc == 3) {
    vtr::exec::run(
        loop, knock(port, loop, names, argv[1], static_cast<std::uint16_t>(std::atoi(argv[2]))),
        port);
    return vtr::end_of_output();
  }
  const auto door = iocp::tcp6_listener::listen(port, {io::ipv6_address::loopback(), 0});
  vtr::exec::run(loop, knock(port, loop, names, "localhost", door.local_endpoint().port()), port);
  return vtr::end_of_output();
} catch (const vtr::failure& e) { // Windows did not say its servers, or no sockets
  return std::puts(e.what()), 1;
}
