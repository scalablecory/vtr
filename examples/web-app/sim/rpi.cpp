// The Raspberry Pi twins' own scenario (board_rpi.hpp): the image's USB bring-up, as on
// QEMU raspi3b (or, in the 3B's LAN9514 build, as on the board), before the stack exists.
#include "twin.hpp"

using namespace m1_sim;

TEST_CASE("m1-sim rpi: USB bring-up finds the CDC-ECM function as the image does") {
  world_cfg c;
  c.clients_per_host = 0;
  sim_world w(c);
  w.app->own_ex.spawn(w.app->bring_up());
  w.run_for(seconds(10));
  REQUIRE(w.app->brought_up);
  CHECK(w.app->c.nic.mac() == app_host::function_mac());
#if defined(VTR_WEB_APP_NIC_LAN95XX)
  // The LAN9514's function on the hub's port 1 (address 2), its receiver and transmitter on.
  CHECK(w.app->fn.tx_on());
  CHECK_EQ(w.app->c.path.port(), function_port);
  CHECK_EQ(w.app->c.path.function().address, 2u);
  CHECK(serial.find("usb: hub ") != std::string::npos);
  CHECK(serial.find("usb: LAN9514 on hub port 1\n") != std::string::npos);
#elif defined(VTR_WEB_APP_BOARD_RPI_3B)
  CHECK(w.app->fn.data_on());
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
  CHECK(w.app->fn.data_on());
  CHECK_EQ(w.app->c.path.function().address, 1u);
#endif
  CHECK(w.app->device_clean());
  // The rest of the image's first boot: the stack, and the line it prints.
  w.app->build_stack(*w.n);
  char line[64];
  const auto m = app_host::function_mac();
  std::snprintf(line, sizeof line, "%s: %s %02x:%02x:%02x:%02x:%02x:%02x", web_app::rpi::board_name,
                web_app::rpi::nic_name, m.bytes[0], m.bytes[1], m.bytes[2], m.bytes[3], m.bytes[4],
                m.bytes[5]);
  CHECK(serial.find(line) != std::string::npos);
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
  // The SD card read at boot (rpi_sd.hpp): its size and the digest of its first 8 blocks,
  // the line rpi_3b's QEMU test looks for.
  REQUIRE(w.app->sd.present());
  const auto want = sd_reader_t::digest_of(std::span(w.app->sc.block(0).data(), 8 * 512));
  CHECK_EQ(w.app->sd.digest(), want);
  std::snprintf(line, sizeof line, "sd: 8192 blocks, the first 8 read at boot, digest %08x\n",
                want);
  CHECK(serial.find(line) != std::string::npos);
  CHECK_EQ(w.app->c.conn_pool.available(), w.app->c.conn_pool.count()); // its buffer back
#endif
}

// Review P13BU-11 on the image's composition: the function lost on the bus (unplugged from
// the hub's port on the 3B, from the root port on the Zero 2 W) and plugged back. The
// supervisor tears the device down, waits for the function and brings it up again; DHCP
// and mDNS see the link go and come back; the clients are served again. In the 3B's
// LAN9514 build the same supervisor keeps the LAN95xx device.
TEST_CASE("m1-sim rpi: a USB loss is recovered: the link goes and comes back, clients served") {
  world_cfg c;
  c.seed = 31;
  c.clients = {seconds(30), minutes(2), instant{seconds(60).ns}}; // each again within 3 min
  c.resolve_every = seconds(30); // the name resolved again soon after the link's return
  sim_world w(c);
  w.start();
  w.run_for(minutes(2));
  REQUIRE(w.app->dhcp->current() == dhcp::state::bound);
  const auto& sup = w.app->c.sup.stats();
  const unsigned events = w.app->link_changes();
  const auto reboots = w.app->dhcp->stats().reboots;
  const auto reprobes = w.app->service->responder.stats().reprobes;
  w.app->unplug_function();
  w.run_for(seconds(5)); // away for longer than an attempt waits for it
  CHECK(!w.app->c.nic.ready());
  CHECK_EQ(sup.losses, 1u);
  CHECK(sup.failed_attempts >= 1u);
  CHECK_EQ(w.app->link_changes(), events + 1); // down
  w.app->replug_function();
  w.run_for(seconds(10));
  REQUIRE(w.app->c.nic.ready());
  CHECK_EQ(sup.recoveries, 1u);
  CHECK_EQ(w.app->link_changes(), events + 2);           // and up
  CHECK(w.app->c.nic.mac() == app_host::function_mac()); // the stack's address still
  // The link's return reached DHCP (the lease confirmed) and mDNS (probed again).
  CHECK_EQ(w.app->dhcp->stats().reboots, reboots + 1);
  CHECK(w.app->service->responder.stats().reprobes > reprobes);
  // Clients are served again.
  std::fill(w.sh.client_succeeded.begin(), w.sh.client_succeeded.end(), false);
  w.run_for(minutes(3));
  CHECK_EQ(w.clients_served(), w.clients_total());
  CHECK(w.app->dhcp->current() == dhcp::state::bound ||
        w.app->dhcp->current() == dhcp::state::renewing);
  CHECK_EQ(sup.losses, 1u);
  CHECK_EQ(w.spins, 0u);
  CHECK(w.app->device_clean());
}

#if defined(VTR_WEB_APP_BOARD_RPI_3B)
TEST_CASE("m1-sim rpi: an empty SD slot is reported and the image comes up all the same") {
  sd_card_inserted = false;
  world_cfg c;
  c.clients_per_host = 0;
  sim_world w(c);
  sd_card_inserted = true;
  w.app->own_ex.spawn(w.app->bring_up());
  w.run_for(seconds(10));
  REQUIRE(w.app->brought_up);
  CHECK(!w.app->sd.present());
  CHECK(serial.find("sd: no card") != std::string::npos);
  std::string stats = "\n";
  web_app::report::to_sink sink{
      [](void* s, std::string_view v) noexcept { static_cast<std::string*>(s)->append(v); },
      &stats};
  w.app->build_stack(*w.n);
  w.app->service->counters(sink);
  CHECK(stats.find("\nsd.present 0 gauge\n") != std::string::npos);
  CHECK(stats.find("\nsd.blocks_read 0\n") != std::string::npos);
  CHECK(w.app->device_clean());
}
#endif
