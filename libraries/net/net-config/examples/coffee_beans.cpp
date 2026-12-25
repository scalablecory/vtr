// A coffee machine that has an address of each family, and orders its beans from a shop that
// it knows by name. With its test, in four networks.
#include <array>
#include <cstdio>
#include <string>
#include <vtr/exec/when_all.hpp>
#include <vtr/net_config/any_address6.hpp>
#include <vtr/net_config/leased_address.hpp>
#include <vtr/net_config/resolver.hpp>
#include <vtr/net_config/testing/office.hpp>

namespace io = vtr::io;
namespace net = vtr::net;
using net::testing::manner;

// guide: machine
struct coffee_machine {
  std::string line4 = "starting", line6 = "starting"; // the two lines of the display
  std::string shop = "not looked up";

  vtr::task<void> run(net::stack& machine, vtr::exec::executor& loop,
                      std::array<vtr::random::key, 3> secrets, io::cancel_token stop) {
    net::leased_address four(machine, loop, {.seed = secrets[0]});
    net::any_address6 six(machine, loop, {.seed = secrets[1]});
    net::resolver names(machine, loop, {.seed = secrets[2]}, four, six); // asks their servers
    io::linked_cancel_source all(stop);
    co_await vtr::exec::when_all(all.source(), four.run(all.token()), six.run(all.token()),
                                 show(four, line4, all.token()), show(six, line6, all.token()),
                                 find_shop(four, names, all.token()));
  }

private:
  // The same for both: an address, or why there is none.
  static vtr::task<void> show(auto& address, std::string& line, io::cancel_token stop) {
    auto now = address.now();
    while (true) {
      line = now.address.is_any() ? describe(now.trouble) : io::text(now.address).c_str();
      const auto next = co_await address.wait_for_change(now, stop);
      if (!next)
        co_return;
      now = *next;
    }
  }
  vtr::task<void> find_shop(net::leased_address& address, auto& names, io::cancel_token stop) {
    if (!co_await address.wait_for_address(stop))
      co_return;
    const auto found = co_await names.resolve("www.example.com", vtr::dns::family::ipv4, stop);
    shop = found.count > 0 ? io::text(found.v4(0)).c_str() : describe(found.code);
  }
};
// guide: end

// guide: test
bool test(const char* what, auto set_up) {
  net::testing::office office;
  set_up(office);
  coffee_machine coffee;
  io::cancel_source stop;
  office.loop.spawn(
      coffee.run(office.machine, office.loop, {{{1, 2}, {3, 4}, {5, 6}}}, stop.token()));
  office.run_for(vtr::time::seconds(20));
  std::printf("%s\n  %s\n  %s\n  the shop: %s\n", what, coffee.line4.c_str(), coffee.line6.c_str(),
              coffee.shop.c_str());
  stop.request_cancel();
  return office.run_to_the_end();
}

int main() {
  using office = net::testing::office;
  bool ran = test("both servers:", [](office& o) { o.router6 = office::router::managed; });
  ran &= test("addresses of one's own:", [](office& o) { o.router6 = office::router::prefix; });
  ran &= test("a server without addresses:", [](office& o) {
    o.router6 = office::router::managed;
    o.dhcp6.now = manner::has_none;
  });
  ran &= test("no IPv6, and a shop that has closed:",
              [](office& o) { o.name_server.hosts[0].name = nullptr; });
  return ran ? 0 : 1;
}
// guide: end
