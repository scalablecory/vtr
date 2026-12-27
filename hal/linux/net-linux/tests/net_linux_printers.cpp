// A program that follows the printers of its network, virtual links too, until Ctrl-C or `kill`,
// for net_linux_printers.py. It connects to each that it is told of, and prints a line:
//   found Hall printer _ipp._tcp at 10.0.1.2:631, a Model 5: ready
//   gone Hall printer _ipp._tcp at 10.0.1.2:631
#include <array>
#include <cstdio>
#include <span>
#include <string>
#include <vtr/core/failure.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/neighbors/service_browser.hpp>
#include <vtr/net/system_network.hpp>

using namespace vtr;

namespace {

// What it says to whoever connects, or why nobody does.
task<std::string> asked(auto& net, const net::service& printer, io::cancel_token stop) {
  try {
    auto line = co_await net.connect(printer.address, stop);
    if (!line)
      co_return "stopped";
    std::array<std::byte, 64> room;
    const auto got = co_await line->read(lease::borrow(room), stop);
    co_return got.status ? std::string(reinterpret_cast<const char*>(room.data()), *got.status)
                         : "silent";
  } catch (const failure& e) {
    co_return e.what();
  }
}

task<void> follow(auto& net, net::service_browser& printers, io::cancel_token stop) {
  while (const auto news = co_await printers.next(stop)) {
    std::printf("%s %s %s at %s", describe(news->what), news->name, news->type,
                io::text(news->address).c_str());
    if (news->what != net::service_change::gone) {
      const std::string model(news->text["ty"].value_or("thing"));
      const std::string said = co_await asked(net, *news, stop);
      std::printf(", a %s: %s", model.c_str(), said.c_str());
    }
    std::puts("");
    std::fflush(stdout);
  }
}

task<void> serve(auto& net, net::service_browser& printers, exec::open_scope& scope) {
  scope.start(printers.run(scope.token()));
  scope.start(follow(net, printers, scope.token()));
  (void)co_await net.ctrl_c();
  scope.cancel();
}

task<void> program(auto& net) {
  net::service_browser printers(net, net::kind::printers, {.links = {.virtual_links = true}});
  co_await exec::with_scope([&](exec::open_scope& scope) { return serve(net, printers, scope); });
}

} // namespace

int main() {
  net::run([](auto& net) { return program(net); });
}
