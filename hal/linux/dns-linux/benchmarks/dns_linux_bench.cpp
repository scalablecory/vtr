// What a lookup costs that no server is asked for: the search through the hosts file, short
// and as long as the ones that block advertisements, and the look at the two files.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <unistd.h>
#include <vtr/bench/bench.hpp>
#include <vtr/dns/hosts.hpp>
#include <vtr/dns/system_resolver.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/random/system.hpp>
#include <vtr/uring/ring.hpp>

using namespace vtr;

namespace {

// `lines` names that are blocked, and the one that is looked for at the end.
std::string hosts_of(int lines) {
  std::string text = "127.0.0.1 localhost\n::1 localhost ip6-localhost\n";
  for (int i = 0; i < lines; ++i)
    text += "0.0.0.0 tracker" + std::to_string(i) + ".advertisements.example\n";
  return text + "192.0.2.77 printer.office printer\n";
}

void search(std::uint64_t n, int lines) {
  const std::string text = hosts_of(lines);
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(dns::find_in_hosts(text, "www.example.com", dns::family::ipv4));
}

task<void> look_up(dns::system_resolver& resolver, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(co_await resolver.resolve("printer", dns::family::ipv4));
}

// Registered by main, and only where there is a ring.
constexpr char resolving[] = "dns-linux: resolve a name of a short hosts file";
void resolve_a_name(std::uint64_t n) {
  uring::ring ring; // before the file, which an abort would leave behind
  if (!ring.init())
    std::abort();
  char path[] = "/tmp/dns_linux_bench_XXXXXX";
  const int file = ::mkstemp(path);
  if (file < 0)
    std::abort();
  ::close(file);
  std::ofstream(path) << hosts_of(10);
  {
    uring::monotonic_clock clock;
    exec::executor loop{time::clock_ref(clock)};
    random::system_source chance;
    dns::system_resolver resolver(ring, loop, chance, {.servers = "/dev/null", .hosts = path});
    exec::run(loop, look_up(resolver, n), ring);
  }
  ::unlink(path);
}

} // namespace

BENCHMARK("dns-linux: search a hosts file of 13 lines", n) { search(n, 10); }
// The smoke run searches 1000 lines, a hundredth of what its name says and what is measured.
BENCHMARK("dns-linux: search a hosts file of 100,000 lines", n) {
  search(n, bench::size(1000, 100'000));
}

int main(int argc, char** argv) {
  if (uring::ring probe; probe.init())
    bench::registrar(resolving, &resolve_a_name);
  else
    std::printf("%s: not measured, as this system gives no io_uring\n", resolving);
  return bench::main(argc, argv);
}
