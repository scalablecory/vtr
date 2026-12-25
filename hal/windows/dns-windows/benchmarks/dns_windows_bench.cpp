// What a lookup costs that no server is asked for, and the question to Windows that a lookup
// asks again after ten seconds, while the loop waits.
#include <vtr/bench/bench.hpp>
#include <vtr/dns/system_resolver.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/iocp/port.hpp>
#include <vtr/iphelper/network.hpp>
#include <vtr/random/system.hpp>

using namespace vtr;

namespace {

task<void> look_up(dns::system_resolver& resolver, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(co_await resolver.resolve("localhost", dns::family::ipv4));
}

} // namespace

BENCHMARK("dns-windows: resolve localhost", n) {
  iocp::port port;
  iocp::monotonic_clock clock;
  exec::executor loop{time::clock_ref(clock)};
  random::system_source chance;
  dns::system_resolver resolver(port, loop, chance);
  exec::run(loop, look_up(resolver, n), port);
}

BENCHMARK("dns-windows: ask Windows for the servers and suffixes", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(iphelper::read_name_settings().servers.size());
}

VTR_BENCH_MAIN
