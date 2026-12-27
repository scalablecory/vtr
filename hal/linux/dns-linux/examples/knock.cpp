// Tells whether somebody listens at a name and a port: knock HOST PORT. The name is found as
// this machine finds it, and each of its addresses is tried.
#include <cstdio>
#include <cstdlib>
#include <vtr/core/failure.hpp>
#include <vtr/core/output.hpp>
#include <vtr/dns/connect.hpp>
#include <vtr/dns/system_resolver.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/random/system.hpp>
#include <vtr/uring/legacy.hpp>
#include <vtr/uring/ring.hpp>

namespace dns = vtr::dns;
namespace io = vtr::io;

// guide: knock
vtr::task<void> knock(vtr::uring::ring& ring, vtr::exec::executor& loop,
                      dns::system_resolver& names, const char* host, std::uint16_t port) {
  // Sockets that reach IPv4 and IPv6 alike.
  vtr::uring::legacy::tcp6_stream_source streams{vtr::uring::tcp6_stream_source{&ring}};
  dns::connector connector(names, streams, loop);

  const auto made = co_await connector.connect(host, port, {});
  if (made.status == dns::connect_status::connected)
    std::printf("somebody listens at %s\n", io::text(made.peer.address()).c_str());
  else
    std::printf("%s\n", describe(made.status));
}
// guide: end

int main(int argc, char** argv) try {
  if (argc != 3)
    return std::puts("usage: knock HOST PORT"), 1;
  vtr::uring::ring ring;
  if (!ring.init())
    return std::puts("this system does not allow io_uring"), 1;
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::random::system_source chance;
  dns::system_resolver names(ring, loop, chance);
  const auto port = static_cast<std::uint16_t>(std::atoi(argv[2]));
  vtr::exec::run(loop, knock(ring, loop, names, argv[1], port), ring);
  return vtr::end_of_output();
} catch (const vtr::failure& e) { // a file that cannot be read, or no sockets
  return std::puts(e.what()), 1;
}
