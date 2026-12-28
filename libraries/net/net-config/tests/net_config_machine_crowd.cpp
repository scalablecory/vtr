// A machine that looks up many names at once, with good name servers and bad ones: each has its
// answer, whatever becomes of the others, and the machine's other sockets stay to be had.
#include "machine_lab.hpp"
#include <cstdio>
#include <format>
#include <vector>

namespace {
struct one_lookup {
  dns::status code = dns::status::server_failure;
  double seconds = 0;
};
struct crowd {
  machine_type& net;
  std::vector<one_lookup> ended;
  std::size_t left = 0;
};
task<void> look_up(crowd& in, machine_type::resolver_type& names, std::size_t which) {
  const time::instant before = in.net.loop().now();
  const std::string name = std::format("name{}.example", which);
  const auto found = co_await names.resolve(name, dns::family::ipv4, io::cancel_token{});
  in.ended[which] = {found.code, since(in.net, before)};
  --in.left;
}
// So many names at once, asked for a moment after the first address is there.
task<std::vector<one_lookup>> looks_up(machine_type& net, std::size_t count) {
  auto names = net.resolver();
  (void)co_await names.resolve("warm.example", dns::family::ipv4, io::cancel_token{});
  crowd all{net, std::vector<one_lookup>(count), count};
  for (std::size_t i = 0; i < count; ++i)
    net.loop().spawn(look_up(all, names, i));
  while (all.left != 0)
    (void)co_await net.loop().sleep_for(10_ms);
  const auto& stats = names.stats();
  std::printf("queries %llu timeouts %llu ignored %llu no_socket %llu\n",
              static_cast<unsigned long long>(stats.queries),
              static_cast<unsigned long long>(stats.timeouts),
              static_cast<unsigned long long>(stats.ignored),
              static_cast<unsigned long long>(stats.no_socket));
  co_return all.ended;
}
} // namespace

TEST_CASE("machine: a hundred names at once are all found") {
  for (const std::size_t count : {1uz, 10uz, 100uz, 1000uz}) {
    office_machine in;
    in.office.name_server.any_other = net::testing::addr(77);
    in.office.network.seg.config().latency = 5_ms;
    const auto ended = net::run(in.net, [&](auto& on) { return looks_up(on, count); });
    std::size_t found = 0;
    double longest = 0;
    for (const one_lookup& each : ended) {
      found += each.code == dns::status::ok ? 1 : 0;
      longest = std::max(longest, each.seconds);
    }
    std::printf("%zu: %zu found, the last after %.3f s\n", count, found, longest);
    CHECK_EQ(found, count);
  }
}
