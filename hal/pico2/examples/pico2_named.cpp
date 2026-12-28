// A board that a computer sees under a number and a name of its own, on a simulated Pico 2.
#include <cstdio>
#include <vtr/pico2/computer.hpp>
#include <vtr/pico2/testing/sim_pico.hpp>
#include <vtr/pico2/testing/sim_usb.hpp>
#include <vtr/usb/usb.hpp>

namespace pico = vtr::pico2;
using vtr::time::milliseconds;

// guide: name
inline constexpr vtr::usb_device::identity mine{
    .vendor = 0x1209, .product = 0x0001, .maker = "me", .name = "my lamp"};
constexpr pico::parts wires(pico::led, pico::usb_text_as<mine>);
// guide: end

// Reads text number `index` of the board, as a computer does to show it.
vtr::task<void> print_text(pico::testing::sim_computer& pc, std::uint8_t index) {
  namespace usb = vtr::usb;
  const auto got = co_await pc.control(usb::get_descriptor(usb::descriptor::string, index, 255));
  for (std::size_t n = 2; n + 1 < got.data.size(); n += 2) // UTF-16, and only ASCII here
    std::putchar(std::to_integer<int>(got.data[n]));
  std::putchar('\n');
}

vtr::task<void> look(pico::testing::sim_computer& pc) {
  co_await pc.wait(milliseconds(100));
  if (!co_await pc.meet())
    co_return;
  co_await print_text(pc, 1);
  co_await print_text(pc, 2);
}

int main() {
  pico::testing::sim_pico board;
  pico::testing::sim_computer pc(board.usb);
  pc.begin(look(pc));
  pico::basic_computer computer(board.chip(), wires);
  (void)computer.start();
  computer.run([](auto& time) -> vtr::task<void> {
    co_await time.sleep_for(milliseconds(500));
  }(computer.time()));
  return pc.ended() && board.faults() == 0 ? 0 : 1;
}
