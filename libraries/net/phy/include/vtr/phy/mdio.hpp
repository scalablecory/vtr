// The MDIO management interface (IEEE 802.3 clause 22.2.4.5 and clause 45.3): what a PHY
// driver needs from the bus a MAC (or a GPIO bit-bang, or a register model) provides.
//
// A clause 22 bus reads and writes 16-bit register 0 to 31 of the PHY at address 0 to 31.
// A clause 45 bus reads and writes 16-bit register 0 to 65535 of MMD (MDIO manageable
// device) 0 to 31 in the port at address 0 to 31. A bus may offer either or both; the
// PHY drivers take only what they use, so a PHY does not know whose bus it is on.
//
// MDIO has no acknowledgement on a write and no presence signal on a read: an absent PHY
// reads as all ones (the line is pulled up). An error from a bus means the bus itself
// failed (its management interface never went idle, say), not that no PHY answered.
//
// mmd_over_c22 reaches a PHY's clause 45 registers through its clause 22 MMD access
// registers 13 and 14 (22.2.4.3.11 and 22.2.4.3.12), for a clause 22 bus with a PHY that
// has MMDs (Energy-Efficient Ethernet's registers, for one).
#pragma once

#include <concepts>
#include <cstdint>
#include <expected>

namespace vtr::phy {

enum class mdio_error : std::uint8_t {
  timeout,   // the bus's management interface did not finish an access within its bound
  bad_frame, // an address or register out of range for the frame
};

template <class B>
concept mdio_bus = requires(B& b, std::uint8_t phy, std::uint8_t reg, std::uint16_t v) {
  { b.read(phy, reg) } -> std::same_as<std::expected<std::uint16_t, mdio_error>>;
  { b.write(phy, reg, v) } -> std::same_as<std::expected<void, mdio_error>>;
};

template <class B>
concept mdio45_bus =
    requires(B& b, std::uint8_t port, std::uint8_t devad, std::uint16_t reg, std::uint16_t v) {
      { b.read45(port, devad, reg) } -> std::same_as<std::expected<std::uint16_t, mdio_error>>;
      { b.write45(port, devad, reg, v) } -> std::same_as<std::expected<void, mdio_error>>;
    };

inline constexpr std::uint8_t max_address = 31; // PHY (port) addresses and devices are 5 bits
inline constexpr std::uint8_t max_c22_register = 31;

// Clause 45 MMD numbers (45.1.1, table 45-1) the drivers use.
namespace mmd {
inline constexpr std::uint8_t pma_pmd = 1, wis = 2, pcs = 3, phy_xs = 4, dte_xs = 5, an = 7,
                              vendor1 = 30, vendor2 = 31;
} // namespace mmd

// Clause 45 access through a clause 22 PHY's MMD access control (register 13) and
// address/data (register 14) registers: the address written, then the data read or
// written with the function "data, no post increment". Four clause 22 accesses each.
template <mdio_bus B>
class mmd_over_c22 {
public:
  static constexpr std::uint8_t mmd_ctrl = 13, mmd_data = 14;
  static constexpr std::uint16_t function_address = 0x0000, function_data = 0x4000;

  explicit mmd_over_c22(B& bus) noexcept : bus_(&bus) {}

  std::expected<std::uint16_t, mdio_error> read45(std::uint8_t port, std::uint8_t devad,
                                                  std::uint16_t reg) noexcept {
    if (auto s = select(port, devad, reg); !s)
      return std::unexpected(s.error());
    return bus_->read(port, mmd_data);
  }
  std::expected<void, mdio_error> write45(std::uint8_t port, std::uint8_t devad, std::uint16_t reg,
                                          std::uint16_t v) noexcept {
    if (auto s = select(port, devad, reg); !s)
      return s;
    return bus_->write(port, mmd_data, v);
  }

private:
  std::expected<void, mdio_error> select(std::uint8_t port, std::uint8_t devad,
                                         std::uint16_t reg) noexcept {
    if (port > max_address || devad > max_address)
      return std::unexpected(mdio_error::bad_frame);
    if (auto r = bus_->write(port, mmd_ctrl, static_cast<std::uint16_t>(function_address | devad));
        !r)
      return r;
    if (auto r = bus_->write(port, mmd_data, reg); !r)
      return r;
    return bus_->write(port, mmd_ctrl, static_cast<std::uint16_t>(function_data | devad));
  }
  B* bus_;
};

} // namespace vtr::phy
