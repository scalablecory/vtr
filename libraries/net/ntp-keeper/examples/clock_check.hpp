// How wrong this computer's clock is, by a time server.
#pragma once

#include <print>
#include <string_view>
#include <vtr/ntp/ask.hpp>
#include <vtr/time/text.hpp>
#include <vtr/timebase/text.hpp>

// guide: check
vtr::task<void> check_clock(auto& net, std::string_view server) {
  const auto told = co_await vtr::ntp::ask(net, server);
  if (told.clock_is_right())
    std::print("this computer's clock is right");
  else
    std::print("this computer's clock is {}", vtr::timebase::format(told.offset).c_str());
  std::println(", give or take {}", vtr::time::text(told.error).c_str());
}
// guide: end
