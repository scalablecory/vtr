// Target program of decision 0244: prints the addresses of the names on its command line, as
// this machine sees them: its servers, its /etc/hosts and localhost. In no CMakeLists.txt: it
// does not compile until the calls exist.
#include <cstdio>
#include <span>
#include <string_view>
#include <vtr/dns/system_resolver.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/random/system.hpp>
#include <vtr/uring/ring.hpp>

namespace dns = vtr::dns;
namespace io = vtr::io;

// guide: host
vtr::task<void> look_up(dns::system_resolver& resolver, std::span<char*> names) {
  for (const std::string_view name : names) {
    const auto found = co_await resolver.resolve(name, dns::family::ipv4, vtr::time::seconds(4));
    if (found.code != dns::status::ok)
      std::printf("%s: %s\n", name.data(), describe(found.code));
    for (std::size_t i = 0; i < found.count; ++i) {
      char address[16] = {};
      io::format(found.v4(i), address);
      std::printf("%s has address %s\n", name.data(), address);
    }
  }
}

int main(int argc, char** argv) {
  vtr::uring::ring ring;
  if (!ring.init())
    return std::puts("this system does not allow io_uring"), 1;
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::random::system_source chance;

  dns::system_resolver resolver(ring, loop, chance);
  vtr::exec::run(loop, look_up(resolver, std::span(argv, argc).subspan(1)), ring);
}
// guide: end
// Prints, for `dns_target localhost printer www.example.com nowhere.example.com grinder.local`
// on a machine whose /etc/hosts has the printer:
//   localhost has address 127.0.0.1
//   printer has address 192.0.2.77
//   www.example.com has address 192.0.2.10
//   nowhere.example.com: there is no such name
//   grinder.local: names under .local are asked for on the local network (mdns), not of a server
// And with a first server that is dead: the first name takes 2 s, the others none.
