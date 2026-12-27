// network-testing: how long a test takes that has nothing to do itself.
#include <vtr/bench/bench.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/net/testing/server.hpp>
#include <vtr/tls/connect.hpp>
#include <vtr/web/testing/server.hpp>

using namespace vtr;
using net::testing::step;

namespace {

task<void> connect(auto& net) {
  auto names = net.resolver();
  const auto lab = co_await net::connect(net, names, "lab.example", 7000);
}
task<void> shake_hands(auto& net) {
  const auto lab = co_await tls::connect(net, "lab.example", 443);
}
// Not an hour: the made-up clock counts 292 years, and 2.6 million hours are more.
task<void> wait_a_minute(auto& net) { co_await net.loop().sleep_for(time::seconds(60)); }

} // namespace

BENCHMARK("made up network: made, a server, one connection to it, and gone", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    net::testing::made_up_network net;
    net::testing::server lab(net, "lab.example", 7000, {step::says("21.5\n")});
    net::run(net, [](auto& on) { return connect(on); });
    bench::do_not_optimize(lab.connections());
  }
}

BENCHMARK("made up network: a wait of a minute", n) {
  net::testing::made_up_network net;
  for (std::uint64_t i = 0; i < n; ++i)
    net::run(net, [](auto& on) { return wait_a_minute(on); });
}

BENCHMARK("made up network: made, an https server, one handshake with it, and gone", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    net::testing::made_up_network net;
    web::testing::server lab(net, "https://lab.example");
    net::run(net, [](auto& on) { return shake_hands(on); });
    bench::do_not_optimize(lab.requests().size());
  }
}

VTR_BENCH_MAIN
