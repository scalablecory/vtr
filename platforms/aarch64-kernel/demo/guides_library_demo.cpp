// The network code of raspberry-pi's usage guide, booted on QEMU's raspi3b:
// hal/raspberry-pi/examples/raspberry_pi_library_pi.cpp itself is linked into this image
// (CMakeLists.txt). The keyboard and the network adapter are on one hub. It gets an address from
// QEMU's DHCP server, and asks the server that the test starts for the books that the test types.
#include "guides_board.hpp"

#include <span>
#include <vtr/io/address.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/raspberry_pi/board.hpp>

bool pi_in_library(vtr::time::clock_ref clock, vtr::exec::executor& time,
                   vtr::aarch64::idle_source& idle, interrupt_source& interrupts,
                   vtr::random::key stack_secret, vtr::random::key address_secret,
                   vtr::io::ipv4_endpoint server);

int vtr::platform::app_main() noexcept {
  if (!map_mmio(phys_addr{0x3f00'0000}, 0x100'0000))
    return 1;
  random::key secrets[2]{{0, 0}, {0, 0}};
  entropy source;
  if (!source.fill(std::as_writable_bytes(std::span(secrets)))) {
    print("guides: no random numbers\n");
    return 1;
  }
  guide_board on;
  const io::ipv4_endpoint server{io::ipv4_address::from_octets(10, 0, 2, 100), 80};
  if (!on.bind("brcm,bcm2708-usb", raspberry_pi::usb_interrupt, 0) ||
      !pi_in_library(time::clock_ref(on.clock), on.time, on.idle, on.interrupts, secrets[0],
                     secrets[1], server))
    return 1;
  print("guides library demo ok\n");
  return 0;
}
