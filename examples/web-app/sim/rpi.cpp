// The Raspberry Pi twins' own scenario (board_rpi.hpp): the image's USB bring-up, as on
// QEMU raspi3b, before the stack exists.
#include "twin.hpp"

using namespace m1_sim;

TEST_CASE("m1-sim rpi: USB bring-up finds the CDC-ECM function as the image does") {
  world_cfg c;
  c.clients_per_host = 0;
  sim_world w(c);
  w.app->own_ex.spawn(w.app->bring_up());
  w.run_for(seconds(10));
  REQUIRE(w.app->usb_up);
  CHECK(w.app->c.nic.mac() == app_host::function_options().mac);
  CHECK(w.app->fn.data_on());
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
  CHECK_EQ(w.app->c.path.port(), function_port);
  CHECK_EQ(w.app->c.path.hub().ports(), 4u);
  // Port 1's device (the LAN9514's Ethernet) is enumerated and passed over, port 2 is empty
  // (not reset), port 3 has it.
  CHECK_EQ(w.app->hub_fn.resets, 2u);
  CHECK(w.app->lan9514_eth.address == 2u);
  CHECK(w.app->lan9514_eth.violations.empty());
  CHECK_EQ(w.app->c.path.function().address, 4u);
  CHECK(serial.find("usb: hub ") != std::string::npos);
  CHECK(serial.find("usb: CDC-ECM on hub port 3\n") != std::string::npos);
#else
  CHECK_EQ(w.app->c.path.function().address, 1u);
#endif
  CHECK(w.app->device_clean());
  // The rest of the image's first boot: the stack, and the line it prints.
  w.app->build_stack(*w.n);
  CHECK(serial.find(std::string(web_app::rpi::board_name) + ": CDC-ECM 02:76:74:72:00:02") !=
        std::string::npos);
}
