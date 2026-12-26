// The next trains from a station, as a web service gives them.
#include <cstdio>
#include <print>
#include <string>
#include <vector>
#include <vtr/json/json.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/uri/text.hpp>
#include <vtr/web/client.hpp>

using namespace vtr;
using namespace vtr::literals;

struct train {
  std::string to;
  int minutes = 0;
  static constexpr auto json = json::members();
};

task<void> show_trains(auto& net, std::string_view station) {
  web::client web(net);
  const auto page = uri::with_query("https://trains.example/next", {{"from", station}});
  auto answer = co_await web.get(page, {.within = 10_s});
  if (!answer.ok()) {
    std::println("no trains: {}", answer.reason()); // 404 Not Found
    co_return;
  }
  const auto text = co_await answer.text();
  if (const auto trains = json::read<std::vector<train>>(text))
    for (const train& next : *trains)
      std::println("{:>3} min  {}", next.minutes, next.to);
  else
    std::println("{}", json::explain(text, trains.error()));
}

int main(int argc, char** argv) try {
  if (argc != 2)
    return std::puts("usage: trains STATION"), 1;
  net::run([&](auto& net) { return show_trains(net, argv[1]); });
} catch (const failure& e) {
  std::println("trains.example: {}", e.what());
  return 1;
}
