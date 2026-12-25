// What a lookup costs that no server is asked for: the look at the two files, and the name in
// a hosts file, short and as long as the ones that block advertisements; and what such a long
// one costs when it is new.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <unistd.h>
#include <vtr/bench/bench.hpp>
#include <vtr/dns/hosts_table.hpp>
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
// The smoke run has 1000 lines, a hundredth of what the names say and what is measured.
int long_list() { return static_cast<int>(bench::size(1000, 100'000)); }

task<void> look_up(dns::system_resolver& resolver, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(co_await resolver.resolve("printer", dns::family::ipv4));
}
task<void> read_and_look_up(dns::system_resolver& resolver, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    resolver.reload();
    bench::do_not_optimize(co_await resolver.resolve("printer", dns::family::ipv4));
  }
}

// `work` with a resolver on a hosts file of `lines` lines, whose table is made.
void with_a_resolver(int lines, std::uint64_t n,
                     task<void> (*work)(dns::system_resolver&, std::uint64_t)) {
  uring::ring ring; // before the file, which an abort would leave behind
  if (!ring.init())
    std::abort();
  char path[] = "/tmp/dns_linux_bench_XXXXXX";
  const int file = ::mkstemp(path);
  if (file < 0)
    std::abort();
  ::close(file);
  std::ofstream(path) << hosts_of(lines);
  {
    uring::monotonic_clock clock;
    exec::executor loop{time::clock_ref(clock)};
    random::system_source chance;
    dns::system_resolver resolver(ring, loop, chance, {.servers = "/dev/null", .hosts = path});
    exec::run(loop, work(resolver, n), ring);
  }
  ::unlink(path);
}

// Registered by main, and only where there is a ring. The time of the second has the first
// reading of its file in it, spread over its many lookups.
constexpr char resolving[] = "dns-linux: resolve a name of a short hosts file";
constexpr char resolving_long[] = "dns-linux: resolve a name of a hosts file of 100,000 lines";
constexpr char reading[] = "dns-linux: read a hosts file of 100,000 lines and make its table";
void resolve_a_name(std::uint64_t n) { with_a_resolver(10, n, look_up); }
void resolve_in_a_long_file(std::uint64_t n) { with_a_resolver(long_list(), n, look_up); }
void read_a_long_file(std::uint64_t n) { with_a_resolver(long_list(), n, read_and_look_up); }

} // namespace

// The mean step: a new table each time that one is ready.
BENCHMARK("dns-linux: one step of making the table of 100,000 lines", n) {
  const std::string text = hosts_of(long_list());
  dns::hosts_table table;
  for (std::uint64_t i = 0; i < n; ++i) {
    if (table.ready())
      table = dns::hosts_table(text, random::key{1, 2});
    table.step();
  }
  bench::do_not_optimize(table);
}

int main(int argc, char** argv) {
  if (uring::ring probe; probe.init()) {
    bench::registrar(resolving, &resolve_a_name);
    bench::registrar(resolving_long, &resolve_in_a_long_file);
    bench::registrar(reading, &read_a_long_file);
  } else {
    std::printf("dns-linux: lookups are not measured, as this system gives no io_uring\n");
  }
  return bench::main(argc, argv);
}
