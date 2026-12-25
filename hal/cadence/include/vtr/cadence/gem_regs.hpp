// The Cadence GEM's register map and bits (Zynq UltraScale+ TRM UG1085, chapter 34, and
// its register reference; checked against QEMU's hw/net/cadence_gem.c): the registers
// gem.hpp's driver uses as regs::reg types, and their fields and descriptor words as
// constants. gem.hpp includes it; the register model (testing/sim_gem.hpp) uses it too.
#pragma once

#include <cstdint>
#include <vtr/regs/regs.hpp>

namespace vtr::cadence {

namespace gem_reg {
using regs::access;
struct nwctrl : regs::reg<0x000, std::uint32_t, access::rw> {};
struct nwcfg : regs::reg<0x004, std::uint32_t, access::rw> {};
struct nwstatus : regs::reg<0x008, std::uint32_t, access::ro> {};
struct dmacfg : regs::reg<0x010, std::uint32_t, access::rw> {};
struct txstatus : regs::reg<0x014, std::uint32_t, access::w1c> {};
struct rxqbase : regs::reg<0x018, std::uint32_t, access::rw> {};
struct txqbase : regs::reg<0x01c, std::uint32_t, access::rw> {};
struct rxstatus : regs::reg<0x020, std::uint32_t, access::w1c> {};
struct isr : regs::reg<0x024, std::uint32_t, access::rc> {};
struct ier : regs::reg<0x028, std::uint32_t, access::wo> {};
struct idr : regs::reg<0x02c, std::uint32_t, access::wo> {};
struct imr : regs::reg<0x030, std::uint32_t, access::ro> {};
struct phymntnc : regs::reg<0x034, std::uint32_t, access::rw> {};
struct hashlo : regs::reg<0x080, std::uint32_t, access::rw> {};
struct hashhi : regs::reg<0x084, std::uint32_t, access::rw> {};
struct spaddr1lo : regs::reg<0x088, std::uint32_t, access::rw> {};
struct spaddr1hi : regs::reg<0x08c, std::uint32_t, access::rw> {};
struct modid : regs::reg<0x0fc, std::uint32_t, access::ro> {};
struct dcfg1 : regs::reg<0x280, std::uint32_t, access::ro> {};
struct dcfg6 : regs::reg<0x294, std::uint32_t, access::ro> {};
struct tbqph : regs::reg<0x4c8, std::uint32_t, access::rw> {};
struct rbqph : regs::reg<0x4d4, std::uint32_t, access::rw> {};
// Priority queue q (1 to 7): its interrupt status (read to clear), queue pointers and
// interrupt disable, at 4 * (q - 1) past these.
inline constexpr std::uint32_t q_isr = 0x400, q_txqbase = 0x440, q_rxqbase = 0x480, q_ier = 0x600,
                               q_idr = 0x620;
} // namespace gem_reg

namespace gem_bits {
inline constexpr std::uint32_t nwctrl_re = 1u << 2, nwctrl_te = 1u << 3, nwctrl_mpe = 1u << 4,
                               nwctrl_clrstat = 1u << 5, nwctrl_tstart = 1u << 9;
inline constexpr std::uint32_t nwcfg_speed100 = 1u << 0, nwcfg_fd = 1u << 1,
                               nwcfg_mcast_hash = 1u << 6, nwcfg_gige = 1u << 10,
                               nwcfg_fcs_remove = 1u << 17, nwcfg_mdc_shift = 18,
                               nwcfg_mdc_mask = 7u << 18, nwcfg_dbw_shift = 21,
                               nwcfg_dbw_mask = 3u << 21;
inline constexpr std::uint32_t nwstatus_mdio_idle = 1u << 2;
inline constexpr std::uint32_t dmacfg_addr64 = 1u << 30, dmacfg_rxbuf_shift = 16,
                               dmacfg_rx_pbuf_full = 3u << 8, dmacfg_tx_pbuf_full = 1u << 10,
                               dmacfg_burst16 = 0x10;
// Transmit status: the errors that stop the transmitter with its queue pointer back at
// the ring's base (retry limit exceeded, a frame corrupted by an AXI error, an underrun,
// an AXI response not OK); a late collision (half duplex only) is not one of them.
inline constexpr std::uint32_t txstatus_retry_limit = 1u << 2, txstatus_go = 1u << 3,
                               txstatus_amba_error = 1u << 4, txstatus_underrun = 1u << 6,
                               txstatus_resp_not_ok = 1u << 8, txstatus_all = 0x1ff,
                               txstatus_errors = txstatus_retry_limit | txstatus_amba_error |
                                                 txstatus_underrun | txstatus_resp_not_ok;
inline constexpr std::uint32_t rxstatus_bna = 1u << 0, rxstatus_all = 0xf;
inline constexpr std::uint32_t isr_rx_complete = 1u << 1, isr_rx_used = 1u << 2,
                               isr_tx_used = 1u << 3, isr_tx_underrun = 1u << 4,
                               isr_tx_retry_limit = 1u << 5, isr_tx_corrupt = 1u << 6,
                               isr_tx_complete = 1u << 7, isr_rx_overrun = 1u << 10,
                               isr_resp_not_ok = 1u << 11, isr_all = 0x07ffffff;
// What init enables with cfg.interrupts: receive, the transmitter stopping (a used
// descriptor read: the end of what was queued; or a frame that failed, after which only
// poll() starts it again) and frames sent, and the errors counted.
inline constexpr std::uint32_t isr_enabled = isr_rx_complete | isr_rx_used | isr_tx_used |
                                             isr_tx_underrun | isr_tx_retry_limit | isr_tx_corrupt |
                                             isr_tx_complete | isr_rx_overrun | isr_resp_not_ok;
inline constexpr std::uint32_t mntnc_c22 = 1u << 30, mntnc_op_addr = 0u << 28,
                               mntnc_op_write = 1u << 28, mntnc_op_read = 2u << 28,
                               mntnc_op_read45 = 3u << 28, mntnc_phy_shift = 23,
                               mntnc_reg_shift = 18, mntnc_must = 2u << 16;
inline constexpr std::uint32_t modid_shift = 16, modid_mask = 0xfff;
// Design configuration 1 bit 23 (irq_read_clear): set, the interrupt status clears when
// read; clear, it clears when its bits are written back.
inline constexpr std::uint32_t dcfg1_dbw_shift = 25, dcfg1_irq_read_clear = 1u << 23,
                               dcfg6_addr64 = 1u << 23, dcfg6_queues = 0xfe;
// Descriptor words.
inline constexpr std::uint32_t rx_used = 1u << 0, rx_wrap = 1u << 1, rx_len_mask = 0x1fff,
                               rx_sof = 1u << 14, rx_eof = 1u << 15;
inline constexpr std::uint32_t tx_used = 1u << 31, tx_wrap = 1u << 30, tx_last = 1u << 15,
                               tx_len_mask = 0x3fff,
                               tx_errors = (1u << 29) | (1u << 27) | (1u << 26) | (7u << 20);
} // namespace gem_bits

} // namespace vtr::cadence
