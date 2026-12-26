// Tests what a program makes of a web service that answers well, badly, strangely or never, on a
// network that the test makes up.
#include <cstdio>
#include <print>
#include <string>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/web/client.hpp>
#include <vtr/web/testing/server.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::testing::step;

// guide: app
// The program's own function.
task<std::string> door_state(auto& net) {
  web::client web(net);
  try {
    auto answer = co_await web.get("https://door.example/state", {.within = 5_s});
    if (!answer.ok())
      co_return "unknown";
    co_return std::string(co_await answer.text(16));
  } catch (const failure& e) {
    co_return std::string("unknown: ") + e.what();
  }
}
// guide: end

int main() {
  // guide: cases
  const auto ask = [](auto& net) { return door_state(net); };
  net::testing::made_up_network net;
  web::testing::server door(net, "https://door.example");
  door.answer("/state", "open");
  std::println("open:    {}", net::run(net, ask));
  door.answer("/state", "", 500);
  std::println("broken:  {}", net::run(net, ask));
  door.answer("/state", std::string(9000, 'x'));
  std::println("chatty:  {}", net::run(net, ask));
  door.plays("/state", {step::says("what do you want?\r\n\r\n")});
  std::println("strange: {}", net::run(net, ask));
  door.plays("/state", {step::says("HTTP/1.1 200 OK\r\n"), step::unplugs()});
  std::println("cut:     {}", net::run(net, ask));
  // guide: end
}
