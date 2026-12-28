// The driver of a UART that nobody here knows, tried against what every receiver promises.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <optional>
#include <string_view>
#include <vtr/serial/receiver.hpp>
#include <vtr/serial/testing/contract.hpp>

namespace serial = vtr::serial;

// A model of the chip, for the test: on a board these are registers.
struct my_chip {
  static constexpr std::size_t depth = 8;
  std::deque<char> held{};
  bool overrun = false, interrupt_on = false;

  void arrives(char c) {
    if (held.size() == depth)
      overrun = true;
    else
      held.push_back(c);
  }
  char read() {
    const char first = held.front();
    held.pop_front();
    return first;
  }
};

// guide: own
struct my_uart {
  my_chip& chip;

  std::uint32_t baud() const noexcept { return 9600; } // what its registers are set to
  void listen(bool on) noexcept { chip.interrupt_on = on; }
  std::optional<serial::character> take() noexcept {
    if (!chip.held.empty())
      return serial::character{chip.read()};
    if (!chip.overrun)
      return std::nullopt;
    chip.overrun = false;
    return serial::character{0, serial::flaw::lost, false}; // somewhere: the chip knows no place
  }
};

struct forgetful_uart : my_uart { // it does not look at the flag
  std::optional<serial::character> take() noexcept {
    chip.overrun = false;
    return my_uart::take();
  }
};

template <class Uart>
struct bench {
  static constexpr std::size_t depth = my_chip::depth;
  my_chip chip{};
  Uart driver{chip};
  Uart& uart() { return driver; }
  void arrives(char c) { chip.arrives(c); }
  bool raised() { return chip.interrupt_on && !chip.held.empty(); }
};

int main() {
  for (const std::string_view broken : {serial::testing::broken_promise<bench<my_uart>>(),
                                        serial::testing::broken_promise<bench<forgetful_uart>>()})
    if (broken.empty())
      std::printf("it keeps every promise\n");
    else
      std::printf("not kept: %.*s\n", static_cast<int>(broken.size()), broken.data());
}
// guide: end
