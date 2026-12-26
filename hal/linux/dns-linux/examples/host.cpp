// Prints the addresses of the names on its command line, as this machine sees them: with its
// name servers and search domains, its /etc/hosts and localhost.
#include <cstdio>
#include <span>
#include <string>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/dns/system_resolver.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/random/system.hpp>
#include <vtr/uring/ring.hpp>

namespace dns = vtr::dns;
namespace io = vtr::io;

vtr::task<void> look_up(dns::system_resolver& resolver, std::span<char*> names, bool& all_found) {
  for (const std::string_view name : names) {
    const auto found = co_await resolver.resolve(name, dns::family::ipv4, vtr::time::seconds(4));
    if (found.code != dns::status::ok) {
      std::printf("%s: %s\n", name.data(), describe(found.code));
      all_found = false;
    }
    const std::string whole(found.full_name()); // shop.example.com for shop
    for (std::size_t i = 0; i < found.count; ++i)
      std::printf("%s has address %s\n", whole.c_str(), io::text(found.v4(i)).c_str());
  }
}

int main(int argc, char** argv) try {
  vtr::uring::ring ring;
  if (!ring.init())
    return std::puts("this system does not allow io_uring"), 1;
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::random::system_source chance;

  dns::system_resolver resolver(ring, loop, chance);
  bool all_found = argc > 1;
  vtr::exec::run(loop, look_up(resolver, std::span(argv, argc).subspan(1), all_found), ring);
  if (std::fflush(stdout) != 0) // a full disk, behind a > on the command line
    return std::perror("the addresses cannot be written"), 1;
  return all_found ? 0 : 1;
} catch (const vtr::failure& e) { // a file that cannot be read, or no sockets
  return std::puts(e.what()), 1;
}
