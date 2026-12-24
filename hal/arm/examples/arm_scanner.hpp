// A till with a barcode scanner on its serial port. The scanner sends the 13 digits of a
// product and the end of a line. arm_scanner.cpp runs this on a model of the port,
// arm_scanner_virt.cpp on the port of QEMU's virt board.
#pragma once

#include <array>
#include <cstddef>
#include <string_view>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/io/stream_util.hpp>

namespace till {

// The last digit is made from the other twelve, so a code with a digit lost shows it.
constexpr bool whole(std::string_view code) {
  unsigned sum = 0;
  for (std::size_t i = 0; i < code.size(); ++i) {
    if (code[i] < '0' || code[i] > '9')
      return false;
    sum += static_cast<unsigned>(code[i] - '0') * (i % 2 == 0 ? 1 : 3);
  }
  return code.size() == 13 && sum % 10 == 0;
}

// Takes codes until `wanted` whole ones have come, or the line ends. Returns how many came.
// What the last read brought behind them is gone. The scanner beeps when it gets a BEL.
vtr::task<int> take_codes(vtr::io::byte_stream auto& scanner, auto& buffers, int wanted,
                          void (*sell)(std::string_view code)) {
  std::array<char, 13> code{};
  std::size_t size = 0; // of this line, also when it is longer than a code
  int taken = 0;
  while (taken < wanted) {
    auto got = co_await scanner.read(buffers.try_acquire());
    if (!got.status || *got.status == 0)
      break;
    for (const std::byte byte : got.buffer.bytes()) { // a part of a line, or two lines
      const char c = std::to_integer<char>(byte);
      if (c != '\r' && c != '\n') {
        if (size < code.size())
          code[size] = c;
        ++size;
        continue;
      }
      if (size == code.size() && whole({code.data(), size})) {
        sell({code.data(), size});
        ++taken;
        auto beep = buffers.try_acquire();
        beep.append(1)[0] = std::byte{'\a'};
        co_await vtr::io::write_all(scanner, std::move(beep));
        if (taken == wanted)
          break; // one read can bring more codes than are wanted
      }
      size = 0;
    }
  }
  co_return taken;
}

} // namespace till
