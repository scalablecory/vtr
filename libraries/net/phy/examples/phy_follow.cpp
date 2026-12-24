// Follows a link for as long as a device runs: cables pulled, a bus that hangs, a PHY gone.
#include "sim_phy.hpp"
#include <cstdint>
#include <cstdio>
#include <optional>
#include <vtr/phy/phy.hpp>

namespace phy = vtr::phy;

// guide: follower
// Starts a PHY, asks it how its link is, and tells `on_change` when that is not what it was.
template <phy::mdio_bus Bus>
class follower {
public:
  follower(Bus& bus, std::uint8_t address, const phy::advertisement& offer = {})
      : bus_(bus), port_(bus, address), offer_(offer) {}

  // Call this once, then again after the seconds that it returns.
  std::uint32_t poll(auto&& on_change) {
    if (const auto id = port_.identify(); !id)
      return id.error() == phy::error::absent ? gone(on_change) : later();
    if (!started_ && !port_.start_autoneg(offer_))
      return later();
    started_ = true;
    const auto change = port_.link_changed();
    if (!change)
      return later();
    if (const auto id = port_.identify(); !id && id.error() == phy::error::absent)
      return gone(on_change); // while we asked: what it said means nothing
    pause_.answered();
    if (change->has_value())
      tell(**change, on_change);
    return pause_.interval;
  }

private:
  std::uint32_t later() { // the bus failed: ask less and less often, once a minute at last
    pause_.failed();
    return pause_.interval;
  }
  std::uint32_t gone(auto&& on_change) {
    // When the PHY comes back it has forgotten its link and what we set, so we do too.
    port_ = phy::c22_phy(bus_, port_.address());
    started_ = false;
    if (told_.up)
      tell({}, on_change);
    return later();
  }
  void tell(const phy::link_status& now, auto&& on_change) {
    told_ = now;
    on_change(now);
  }

  Bus& bus_;
  phy::c22_phy<Bus> port_;
  phy::advertisement offer_;
  bool started_ = false;
  phy::poll_backoff pause_;
  phy::link_status told_;
};
// guide: end

int main() {
  phy::testing::sim_mdio bus;
  bus.add_c22(3);
  follower port(bus, 3);
  std::uint32_t now = 0, next = 0;
  const auto run_until = [&](std::uint32_t end, const char* what) {
    std::printf("%s\n", what);
    for (; next < end; next += port.poll([&](const phy::link_status& link) {
           // Here a program tells its network device, and its stack.
           std::printf("%4u s  %s, %u Mb/s\n", now, link.up ? "up" : "down", link.mbps);
         }))
      now = next;
  };

  run_until(3, "the cable is in");
  bus.set_cable(3, false); // and in again before anyone looks
  bus.set_cable(3, true);
  (void)phy::c22_phy(bus, 3).start_autoneg(); // a real PHY does this by itself
  run_until(6, "the cable was out for a moment");

  bus.accesses = 0;
  bus.fail_from = 0;
  run_until(120, "the bus hangs");
  std::printf("%4ld reads in two minutes\n", bus.accesses);
  bus.fail_from = -1;
  run_until(200, "it works again");

  bus.c22p[3].present = false;
  run_until(210, "the PHY loses its power");
  bus.add_c22(3); // as new: all its registers at their defaults
  run_until(400, "and has it again");
}
