// A program that stays, and says when a printer comes, moves or goes, until Ctrl-C. The evening is
// made up, and takes a moment.
#include <print>
#include <vtr/exec/with_scope.hpp>
#include <vtr/neighbors/service_browser.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_neighbor.hpp>
#include <vtr/net/testing/made_up_network.hpp>

using namespace vtr;
using namespace vtr::literals;

// guide: follow
task<void> say_news(net::service_browser& printers, io::cancel_token stop) {
  while (const auto news = co_await printers.next(stop))
    std::println("{} {} at {}", describe(news->what), news->name, io::text(news->address).c_str());
}

task<void> until_ctrl_c(auto& net, net::service_browser& printers, exec::open_scope& scope) {
  scope.start(printers.run(scope.token())); // it asks and listens while this runs
  scope.start(say_news(printers, scope.token()));
  (void)co_await net.ctrl_c(scope.token()); // or until one of the two fails
  scope.cancel();
}

task<void> watch_printers(auto& net) {
  net::service_browser printers(net, net::kind::printers);
  co_await exec::with_scope(
      [&](exec::open_scope& scope) { return until_ctrl_c(net, printers, scope); });
}
// guide: end

task<void> evening(net::testing::made_up_network& home, net::testing::made_up_neighbor& printer) {
  co_await home.loop().sleep_for(10_s);
  std::println("- its router gives it another address");
  printer.give_address(io::ipv4_address::from_octets(192, 0, 2, 77));
  co_await home.loop().sleep_for(5_min);
  std::println("- somebody pulls its plug");
  printer.unplug();
  co_await home.loop().sleep_for(5_min);
  std::println("- and puts it in again");
  printer.plug_in();
  co_await home.loop().sleep_for(10_s);
  home.press_ctrl_c();
}

int main() {
  net::testing::made_up_network home;
  net::testing::made_up_neighbor printer(home, net::testing::made_up_link::cable, "study",
                                         {.offers = {{"Study", "_ipp._tcp", 631}}});
  home.loop().spawn(evening(home, printer));
  net::run(home, [](auto& net) { return watch_printers(net); });
}
