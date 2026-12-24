// Target program of decision 0244: one coffee machine for both families, and its test. In no
// CMakeLists.txt: it does not compile until the calls exist.
#include <cstdio>
#include <string>
#include <vtr/exec/when_all.hpp>
#include <vtr/net_config/any_address6.hpp>
#include <vtr/net_config/leased_address.hpp>
#include <vtr/net_config/testing/office.hpp>

namespace io = vtr::io;
namespace net = vtr::net;
using net::testing::manner;

// guide: machine
struct coffee_machine {
  std::string line4 = "starting", line6 = "starting"; // the two lines of the display

  vtr::task<void> run(net::stack& machine, vtr::exec::executor& loop, vtr::random::key secret,
                      vtr::random::key other_secret, io::cancel_token stop) {
    net::leased_address four(machine, loop, {.seed = secret});
    net::any_address6 six(machine, loop, {.seed = other_secret});
    io::linked_cancel_source all(stop);
    co_await vtr::exec::when_all(all.source(), four.run(all.token()), six.run(all.token()),
                                 show(four, line4, all.token()), show(six, line6, all.token()));
  }

private:
  // The same for both: an address, or why there is none.
  static vtr::task<void> show(auto& address, std::string& line, io::cancel_token stop) {
    auto now = co_await address.wait_for_address(vtr::time::seconds(15), stop);
    typename std::remove_reference_t<decltype(address)>::address_type shown;
    do {
      shown = now.value_or(decltype(shown){});
      char text[48] = {};
      io::format(shown, text);
      line = shown.is_any() ? describe(address.last_trouble()) : text;
      now = co_await address.wait_for_change(shown, stop);
    } while (now);
  }
};
// guide: end

// guide: test
bool test(const char* what, auto set_up) {
  net::testing::office office;
  set_up(office);
  coffee_machine coffee;
  io::cancel_source stop;
  office.loop.spawn(coffee.run(office.machine, office.loop, vtr::random::key{1, 2},
                               vtr::random::key{3, 4}, stop.token()));
  office.run_for(vtr::time::seconds(20));
  std::printf("%s\n  %s\n  %s\n", what, coffee.line4.c_str(), coffee.line6.c_str());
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
  ran &= test("no IPv6:", [](office& o) { o.router6 = office::router::none; });
  return ran ? 0 : 1;
}
// guide: end
// Prints (the address that the machine makes itself depends on its MAC address):
//   both servers:
//     10.0.0.50
//     2001:db8::50
//   addresses of one's own:
//     10.0.0.50
//     2001:db8:0:1:...
//   a server without addresses:
//     10.0.0.50
//     a server answers, but has no address for us
//   no IPv6:
//     10.0.0.50
//     no router tells of an address
