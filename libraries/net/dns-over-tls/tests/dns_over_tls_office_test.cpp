// dns::over_tls on the native stack, the twin of a machine without an operating system: a
// net::machine in a made-up office whose cable loses frames. Whatever is lost, a name has the
// address in private that it has in the clear, and the name server in the clear hears of none.
#include "../examples/private_office.hpp"

#include <optional>
#include <string>
#include <vector>
#include <vtr/dns/over_tls.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/net_config/testing/office_board.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/client.hpp>

using namespace vtr;
using namespace vtr::literals;

namespace {

struct christmas_eve { // the office's day
  std::uint64_t unix_ms() const noexcept { return private_office::begin * 1000ull; }
};

constexpr const char* asked[] = {"clinic.example", "www.example.com", "nobody.example"};

// What a resolver says to every name of `asked`, for both families.
task<std::string> look_up(auto& net) {
  std::string out;
  auto names = net.resolver();
  for (const char* const name : asked)
    for (const auto family : {dns::family::ipv4, dns::family::ipv6}) {
      const auto found = co_await names.resolve(name, family);
      out += dns::describe(found.code);
      for (std::size_t i = 0; i < found.count; ++i) {
        out += ' ';
        out += family == dns::family::ipv4 ? io::text(found.v4(i)).c_str()
                                           : io::text(found.v6(i)).c_str();
      }
      out += "; ";
    }
  co_return out;
}

struct seen {
  std::string in_private, in_the_clear, page;
  unsigned leaked = 0;  // questions in the clear while the names were private
  unsigned counted = 0; // and afterwards, when they were not
};

task<void> visit(auto& plain, private_office& servers, std::string& page_text) {
  christmas_eve clock;
  dns::over_tls net(plain, {{.address = "10.0.0.20", .name = "dns.example"}},
                    {.authorities = servers.roots(), .clock = clock});
  web::client web(net, {.authorities = servers.roots(), .clock = clock});
  auto page = co_await web.get("https://clinic.example/today", {.within = 60_s});
  page_text = co_await page.text();
}

task<void> compare(auto& plain, net::testing::office& at, private_office& servers, seen& out) {
  co_await visit(plain, servers, out.page);
  christmas_eve clock;
  dns::over_tls net(plain, {{.address = "10.0.0.20", .name = "dns.example"}},
                    {.authorities = servers.roots(), .clock = clock});
  out.in_private = co_await look_up(net);
  out.leaked = at.name_server.queries;
  out.in_the_clear = co_await look_up(plain);
  out.counted = at.name_server.queries;
}

seen run_with(std::uint64_t seed, double loss) {
  net::testing::office at(seed);
  net::testing::office_board board(at);
  private_office servers(at);
  servers.page = "2 white, 1 blue";
  servers.names.hosts[1] = at.name_server.hosts[0];
  at.name_server.hosts[1] = servers.names.hosts[0];
  io::cancel_source evening;
  at.loop.spawn(servers.run(evening.token()));
  at.network.seg.config().loss = loss;
  net::machine net(board);
  seen out;
  try {
    net::run(net, [&](auto& plain) { return compare(plain, at, servers, out); });
  } catch (const failure& e) {
    out.page = e.what();
  }
  at.network.seg.config().loss = 0;
  at.finish(evening);
  return out;
}

task<void> speak_after(net::testing::office& at, time::duration silent) {
  (void)co_await at.loop.sleep_for(silent);
  at.dhcp.now = net::testing::manner::honest;
}
// What a program prints when the network's address server says nothing
// for `silent`, or when the cable is out.
std::string first_visit(time::duration silent, bool cable) {
  net::testing::office at;
  net::testing::office_board board(at);
  private_office servers(at);
  servers.page = "2 white, 1 blue";
  io::cancel_source evening;
  at.loop.spawn(servers.run(evening.token()));
  at.dhcp.now = net::testing::manner::silent;
  at.loop.spawn(speak_after(at, silent));
  net::machine net(board);
  if (!cable)
    net.card().unplug();
  std::string said;
  try {
    net::run(net, [&](auto& plain) -> task<void> { return visit(plain, servers, said); });
  } catch (const failure& e) {
    said = e.what();
  }
  at.finish(evening);
  return said;
}

} // namespace

TEST_CASE("the first private lookup waits for the machine's address, as its other calls do") {
  CHECK_EQ(first_visit(12_s, true), "2 white, 1 blue");
}

TEST_CASE("a machine without an address or a cable says that, and not that no server answers") {
  CHECK_EQ(first_visit(60_min, true),
           "this machine has no address: nobody on its network gave it one");
  CHECK_EQ(first_visit(0_s, false),
           "this machine has no link: no cable is plugged in, or its other end is off");
}

TEST_CASE("a machine finds the same in private as in the clear, whatever the cable loses") {
  for (std::uint64_t seed = 1; seed <= 20; ++seed) {
    const seen out = run_with(seed, seed % 4 == 0 ? 0 : 0.03);
    const std::string which = "seed " + std::to_string(seed) + ": ";
    CHECK_EQ(which + out.page, which + "2 white, 1 blue");
    CHECK_EQ(out.in_private, "found 10.0.0.20; it has no address of this kind; "
                             "found 192.0.2.10; found 2001:db8:0:2::10; "
                             "there is no such name; there is no such name; ");
    CHECK_EQ(out.in_private, out.in_the_clear);
    CHECK_EQ(out.leaked, 0u);
    CHECK(out.counted >= 6); // it does count
  }
}
