// What a call takes over the loopback interface, with a server that is made up and runs in this
// program too, so its half is in each number. What memcached itself takes is in none.
#include <cstdint>
#include <string>
#include <vtr/bench/bench.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/memcached/cache.hpp>
#include <vtr/memcached/testing/beside.hpp>
#include <vtr/net/system_network.hpp>

using namespace vtr;

namespace {

task<void> ask(memcached::cache& of, std::uint64_t& left, std::size_t size) {
  while (left != 0) {
    --left;
    const auto got = co_await of.get("session:4f1c");
    if (!got || got.text().size() != size)
      panic("memcached_bench: another value");
  }
}
// `times` gets of a value of `size` bytes, as many of them at once as `together`.
task<void> gets(memcached::cache& of, auto& server, std::uint64_t times, unsigned together,
                std::size_t size) {
  server.entries["session:4f1c"] = {std::string(size, 'v')};
  std::uint64_t left = times;
  co_await exec::with_scope([&](exec::open_scope& scope) {
    for (unsigned number = 0; number < together; ++number)
      scope.start(ask(of, left, size));
  });
}
void run(std::uint64_t times, unsigned together, std::size_t size) {
  net::run(memcached::testing::beside([=](auto&, memcached::cache& of, auto& server) {
    server.logs = false;
    return gets(of, server, times, together, size);
  }));
}

} // namespace

BENCHMARK("memcached: get of 100 bytes, one after the other", n) { run(n, 1, 100); }
BENCHMARK("memcached: get of 100 bytes, 64 at once", n) { run(n, 64, 100); }
BENCHMARK("memcached: get of 100,000 bytes", n) { run(n, 1, 100'000); }

VTR_BENCH_MAIN
