// Prints the addresses of the names on its command line, as this PC sees them: with its name
// servers and suffixes, its hosts file and localhost.
#include <cstdio>
#include <span>
#include <string>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/core/output.hpp>
#include <vtr/dns/system_resolver.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/iocp/port.hpp>
#include <vtr/random/system.hpp>

namespace dns = vtr::dns;
namespace io = vtr::io;

vtr::task<void> look_up(dns::system_resolver& resolver, std::span<char*> names) {
  for (const std::string_view name : names) {
    const auto found = co_await resolver.resolve(name, dns::family::ipv4, vtr::time::seconds(4));
    if (found.code != dns::status::ok)
      std::printf("%s: %s\n", name.data(), describe(found.code));
    const std::string whole(found.full_name()); // printer.office.example for printer
    for (std::size_t i = 0; i < found.count; ++i)
      std::printf("%s has address %s\n", whole.c_str(), io::text(found.v4(i)).c_str());
  }
}

int main(int argc, char** argv) try {
  vtr::iocp::port port;
  vtr::iocp::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::random::system_source chance;

  dns::system_resolver resolver(port, loop, chance);
  vtr::exec::run(loop, look_up(resolver, std::span(argv, argc).subspan(1)), port);
  return vtr::end_of_output();    // 1 when a full disk did not take all of it
} catch (const vtr::failure& e) { // Windows did not say its servers, or no sockets
  return std::puts(e.what()), 1;
}
