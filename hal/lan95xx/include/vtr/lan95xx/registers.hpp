// The LAN95xx register map, its bits, the internal PHY's registers and the bulk frame
// formats' constants, from the LAN9500/LAN9500A and LAN9512/LAN9514 datasheets; and the
// two decisions made from them without I/O: the duplex both ends' abilities give, and the
// frame length an RX status word gives. lan95xx.hpp's device uses them; the function
// model (testing/sim_lan95xx.hpp) answers with them.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vtr/time/time.hpp>

namespace vtr::lan95xx {

// The vendor register requests (bRequest; wIndex the register, wLength 4).
inline constexpr std::uint8_t request_write = 0xa0, request_read = 0xa1;

namespace reg {
inline constexpr std::uint16_t id_rev = 0x00, int_sts = 0x08, rx_cfg = 0x0c, tx_cfg = 0x10,
                               hw_cfg = 0x14, pm_ctrl = 0x20, afc_cfg = 0x2c, burst_cap = 0x38,
                               int_ep_ctl = 0x68, bulk_in_dly = 0x6c, mac_cr = 0x100, addrh = 0x104,
                               addrl = 0x108, mii_addr = 0x114, mii_data = 0x118, flow = 0x11c,
                               coe_cr = 0x130;
} // namespace reg

namespace bits {
inline constexpr std::uint32_t int_sts_phy = 1u << 15;
inline constexpr std::uint32_t tx_cfg_on = 1u << 2;
inline constexpr std::uint32_t hw_cfg_bir = 1u << 12, hw_cfg_mef = 1u << 5, hw_cfg_lrst = 1u << 3,
                               hw_cfg_bce = 1u << 1;
inline constexpr std::uint32_t pm_ctrl_phy_rst = 1u << 4;
inline constexpr std::uint32_t int_ep_phy = 1u << 15;
inline constexpr std::uint32_t mac_cr_rxall = 1u << 31, mac_cr_fdpx = 1u << 20,
                               mac_cr_mcpas = 1u << 19, mac_cr_prms = 1u << 18,
                               mac_cr_txen = 1u << 3, mac_cr_rxen = 1u << 2;
inline constexpr std::uint32_t mii_busy = 1u << 0, mii_write = 1u << 1;
inline constexpr std::uint32_t rx_sts_es = 1u << 15; // error summary
inline constexpr std::uint32_t tx_cmd_a_first = 1u << 13, tx_cmd_a_last = 1u << 12;
inline constexpr std::uint32_t afc_default = 0x00f830a1;
} // namespace bits

// The internal PHY (its MII address is 1) and its registers.
namespace phy {
inline constexpr std::uint32_t address = 1;
inline constexpr std::uint8_t bmcr = 0, bmsr = 1, advertise = 4, lpa = 5, int_src = 29,
                              int_mask = 30;
inline constexpr std::uint16_t bmcr_reset = 0x8000, bmcr_anenable = 0x1000, bmcr_anrestart = 0x0200;
inline constexpr std::uint16_t bmsr_link = 0x0004;
inline constexpr std::uint16_t adv_csma = 0x0001, adv_10half = 0x0020, adv_10full = 0x0040,
                               adv_100half = 0x0080, adv_100full = 0x0100;
inline constexpr std::uint16_t adv_all =
    adv_csma | adv_10half | adv_10full | adv_100half | adv_100full;
inline constexpr std::uint16_t int_link_down = 0x0010, int_anegcomplete = 0x0040;
} // namespace phy

inline constexpr std::uint16_t ethernet_header = 14;
inline constexpr std::uint16_t max_frame = 1514; // without FCS; no VLAN tag
inline constexpr std::uint32_t rx_status_bytes = 4, fcs_bytes = 4, tx_command_bytes = 8;
inline constexpr int reset_polls = 100;
inline constexpr time::duration reset_poll = time::milliseconds(10);
inline constexpr int mii_polls = 100;

// Full duplex when the best mode both ends advertise is a full-duplex one (IEEE 802.3
// 28B.3 priority: 100 full, 100 half, 10 full, 10 half).
constexpr bool full_duplex(std::uint16_t advertise, std::uint16_t partner) noexcept {
  const std::uint16_t common = advertise & partner;
  if (common & phy::adv_100full)
    return true;
  if (common & phy::adv_100half)
    return false;
  return (common & phy::adv_10full) != 0;
}

// What an RX status word says: the frame's length without its FCS, or nothing for an
// error, a length shorter than an Ethernet header plus FCS or longer than max_frame plus
// FCS, or one the `available` bytes after the status word do not hold.
constexpr std::optional<std::uint16_t> rx_frame_length(std::uint32_t status,
                                                       std::size_t available) noexcept {
  if (status & bits::rx_sts_es)
    return std::nullopt;
  const std::uint32_t n = (status >> 16) & 0x3fff;
  if (n < ethernet_header + fcs_bytes || n > max_frame + fcs_bytes || n > available)
    return std::nullopt;
  return static_cast<std::uint16_t>(n - fcs_bytes);
}

} // namespace vtr::lan95xx
