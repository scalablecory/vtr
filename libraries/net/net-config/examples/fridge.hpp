// A fridge that asks a web page how cold to be. The same code runs on a PC, in a test and in a
// device: what is another there is the network.
#pragma once

#include <charconv>
#include <cstdio>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/network.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/client.hpp>

// guide: fridge
using namespace vtr;
using namespace vtr::literals;

// The number on the page, if there is nothing else and a fridge can do that.
inline std::optional<int> degrees_in(std::string_view page) {
  int degrees = 0;
  const char* const end = page.data() + page.size();
  const auto read = std::from_chars(page.data(), end, degrees);
  const std::string_view rest(read.ptr, end);
  if (read.ec != std::errc{} || degrees < 1 || degrees > 9 ||
      rest.find_first_not_of(" \r\n") != rest.npos)
    return std::nullopt;
  return degrees;
}

// Looks, and two seconds later again, for as long as the fridge is on. Whatever the network does,
// it goes on cooling as before, and its display says what is wrong.
template <net::network Network>
task<void> keep_cold(Network& net, io::cancel_token off) {
  web::client web(net);
  std::string on_display;
  const auto display = [&](std::string line) {
    if (line != on_display)
      std::println("display: {}", line);
    std::fflush(stdout);
    on_display = std::move(line);
  };
  while (!off.requested()) {
    try {
      auto page = co_await web.get("http://lab.example/degrees", {.within = 15_s}, off);
      if (page && !page->ok()) {
        display(std::string(page->reason()));
      } else if (page) {
        const auto text = co_await page->text(100, off);
        const auto degrees = degrees_in(text.value_or(""));
        if (text)
          display(degrees ? std::format("{} degrees", *degrees) : "no number from 1 to 9 there");
      }
    } catch (const failure& e) { // no cable, no address, no such name, nobody answers
      display(e.what());
    }
    (void)co_await net.loop().sleep_for(2_s, off);
  }
}
// guide: end
