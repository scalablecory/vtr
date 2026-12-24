// The ZCU102 code of cadence's usage guide, booted on QEMU's xlnx-zcu102:
// hal/cadence/examples/cadence_board.cpp itself is linked into this image (CMakeLists.txt), and
// says who is on QEMU's own small network, 10.0.2.0. The device tree gives it the controller.
#include <cstdint>
#include <limits>
#include <vtr/io/address.hpp>
#include <vtr/platform/board.hpp>
#include <vtr/platform/platform.hpp>

unsigned scan_network(std::uint64_t base, std::uint32_t clock_hz, vtr::io::mac_address mac,
                      vtr::io::ipv4_address network);

int vtr::platform::app_main() noexcept {
  const auto found = board::find_gem(tree());
  if (!found || found->pclk_hz > std::numeric_limits<std::uint32_t>::max() ||
      !map_mmio(phys_addr{found->base}, 0x1000))
    return 1;
  const unsigned machines = scan_network(found->base, static_cast<std::uint32_t>(found->pclk_hz),
                                         {}, io::ipv4_address::from_octets(10, 0, 2, 0));
  print("%u machines\n", machines);
  return machines != 0 ? 0 : 1;
}
