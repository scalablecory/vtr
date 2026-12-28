// What a program does with a scale at a serial port, whatever UART that is.
#pragma once

#include <array>
#include <cstdio>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>

// guide: scale
// Shows each weight that the scale sends, and how many of its lines were bad so far.
vtr::task<void> show_weights(auto& port, vtr::io::cancel_token stop) {
  std::array<char, 32> room;
  while (const auto weight = co_await port.read_line(room, stop)) {
    std::printf("%.*s", static_cast<int>(weight->size()), weight->data());
    if (const auto bad = port.stats().dropped(); bad != 0)
      std::printf("   (bad lines so far: %llu)", static_cast<unsigned long long>(bad));
    std::printf("\n");
  }
}
// guide: end
