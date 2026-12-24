// How long each question to Windows holds the thread that asks: what decides whether a
// server may ask on its loop.
#include <array>
#include <vtr/bench/bench.hpp>
#include <vtr/iphelper/network.hpp>

using namespace vtr;

BENCHMARK("iphelper: name_servers", n) {
  std::array<io::ipv4_address, 3> servers{};
  std::size_t found = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    found += iphelper::name_servers(servers);
  bench::do_not_optimize(found);
}
BENCHMARK("iphelper: default_interface", n) {
  std::uint32_t acc = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    acc += iphelper::default_interface();
  bench::do_not_optimize(acc);
}
BENCHMARK("iphelper: read_interface", n) {
  const std::uint32_t index = iphelper::default_interface();
  std::array<iphelper::address6, 4> addresses{};
  std::size_t acc = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    acc += iphelper::read_interface(index, addresses).count6;
  bench::do_not_optimize(acc);
}
BENCHMARK("iphelper: change_watch, made and destroyed", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    const iphelper::change_watch watch([](void*) noexcept {}, nullptr);
}

VTR_BENCH_MAIN
