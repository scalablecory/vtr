// The way to a PHY through a network device of your own: a bus is two functions.
#include <cstdint>
#include <cstdio>
#include <expected>
#include <vtr/phy/phy.hpp>
#include <vtr/phy/testing/sim_mdio.hpp>

namespace phy = vtr::phy;

// The bench: a network device with one register for its management port, 32 bits wide.
// Bit 31 starts an access and stays set until it is over, bit 30 says write; then come the
// PHY's address (5 bits), the register (5 bits) and, below them, the 16 bits of data.
struct network_device {
  phy::testing::sim_mdio wire;
  std::uint32_t management = 0;
  int busy = 0; // how often it still says that it is not done
  bool stuck = false;

  void write_management(std::uint32_t v) {
    const auto address = static_cast<std::uint8_t>(v >> 21 & 31);
    const auto reg = static_cast<std::uint8_t>(v >> 16 & 31);
    if (v & 1u << 30)
      (void)wire.write(address, reg, static_cast<std::uint16_t>(v));
    else
      v = (v & ~0xffffu) | *wire.read(address, reg);
    management = v;
    busy = 3;
  }
  std::uint32_t read_management() {
    if (!stuck && (busy == 0 || --busy == 0))
      management &= ~(1u << 31);
    return management;
  }
};

// guide: bus
class my_mdio {
public:
  explicit my_mdio(network_device& device) : device_(&device) {}

  std::expected<std::uint16_t, phy::mdio_error> read(std::uint8_t address, std::uint8_t reg) {
    return access(address, reg, 0);
  }
  std::expected<void, phy::mdio_error> write(std::uint8_t address, std::uint8_t reg,
                                             std::uint16_t value) {
    if (const auto done = access(address, reg, 1u << 30 | value); !done)
      return std::unexpected(done.error());
    return {};
  }

private:
  std::expected<std::uint16_t, phy::mdio_error> access(std::uint8_t address, std::uint8_t reg,
                                                       std::uint32_t rest) {
    if (address > phy::max_address || reg > phy::max_c22_register)
      return std::unexpected(phy::mdio_error::bad_frame);
    if (const auto last = finished(); !last) // the one before, which we may have given up on
      return last;
    device_->write_management(1u << 31 | std::uint32_t{address} << 21 | std::uint32_t{reg} << 16 |
                              rest);
    return finished();
  }

  // Waits until the device has no access under way, and returns what the last one read.
  std::expected<std::uint16_t, phy::mdio_error> finished() {
    for (int tries = 0; tries < 10'000; ++tries) // an access takes 26 us or more
      if (const std::uint32_t v = device_->read_management(); (v & 1u << 31) == 0)
        return static_cast<std::uint16_t>(v);
    return std::unexpected(phy::mdio_error::timeout);
  }
  network_device* device_;
};
// guide: end

int main() {
  network_device device;
  device.wire.add_c22(7);

  // guide: use
  my_mdio bus(device);
  if (const auto address = phy::find_c22(bus)) {
    const auto id = phy::c22_phy(bus, *address).identify();
    if (id)
      std::printf("PHY %u: maker %06x, model %u, revision %u\n", *address, id->oui, id->model,
                  id->revision);
  }
  // guide: end

  device.stuck = true;
  const auto address = phy::find_c22(bus);
  std::printf("stuck: %s\n",
              !address && address.error() == phy::error::bus ? "the bus failed" : "not noticed");
}
