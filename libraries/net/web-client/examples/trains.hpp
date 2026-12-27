// The next trains from a station and where each of them stops there, as a web service gives them:
// the program that trains.cpp runs on this system's network, and trains_test.cpp on one that it
// makes up.
#pragma once

#include <format>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/json/json.hpp>
#include <vtr/uri/text.hpp>
#include <vtr/web/client.hpp>

using namespace vtr;
using namespace vtr::literals;

struct train {
  int number = 0;
  std::string to;
  int minutes = 0;
  static constexpr auto json = json::members();
};
struct place {
  std::string platform;
  static constexpr auto json = json::members();
};

// What the service says there. Without it, prints why.
template <class What>
task<std::optional<What>> load(auto& web, std::string_view address) {
  auto answer = co_await web.get(address, {.within = 10_s});
  if (!answer.ok()) {
    std::println("{}: {}", address, answer.reason()); // 404 Not Found
    co_return std::nullopt;
  }
  const auto text = co_await answer.text();
  auto what = json::read<What>(text);
  if (what)
    co_return std::move(*what);
  std::println("{}", json::explain(text, what.error()));
  co_return std::nullopt;
}

task<void> show_trains(auto& net, std::string_view station) {
  web::client web(net);
  const auto page = uri::with_query("https://trains.example/next", {{"from", station}});
  const auto trains = co_await load<std::vector<train>>(web, page);
  if (!trains)
    co_return;
  for (const train& next : *trains) {
    const auto its_page = std::format("https://trains.example/trains/{}", next.number);
    const auto stop = co_await load<place>(web, its_page);
    std::println("{:>3} min  {:<12}{}", next.minutes, next.to, stop ? stop->platform : "?");
  }
}
