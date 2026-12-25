// Intel 82574L (QEMU's `e1000e`), from the 82574 GbE Controller Family Datasheet: queue 0
// with legacy descriptors (7.1.4.1 receive, 7.2.10.1 transmit), MSI-X through IVAR (10.2.4.9:
// a 3-bit vector and a valid bit per cause; RxQ0 at bits 0-3, Other at bits 16-19) with
// EIAC (10.2.4.8) clearing the cause when the message is sent.
//
// In MSI-X mode a cause whose message was sent is also masked (its IMS bit cleared) unless
// CTRL_EXT.IAME: the driver sets IMS again for receive after taking completed descriptors
// (rearm_rx), and for link changes in ack_link, as Linux's e1000e does.
#pragma once

#include <vtr/e1000/nic.hpp>

namespace vtr::e1000 {

struct e1000e_chip {
  static constexpr std::uint16_t pci_device = 0x10d3;
  static constexpr std::uint16_t msix_vectors = 5;
  static constexpr bool restart_autoneg = false; // the MAC reset leaves the PHY linked

  struct rdbal : regs::reg<0x2800, std::uint32_t, regs::access::rw> {};
  struct rdbah : regs::reg<0x2804, std::uint32_t, regs::access::rw> {};
  struct rdlen : regs::reg<0x2808, std::uint32_t, regs::access::rw> {};
  struct rdh : regs::reg<0x2810, std::uint32_t, regs::access::rw> {};
  struct rdt : regs::reg<0x2818, std::uint32_t, regs::access::rw> {};
  struct tdbal : regs::reg<0x3800, std::uint32_t, regs::access::rw> {};
  struct tdbah : regs::reg<0x3804, std::uint32_t, regs::access::rw> {};
  struct tdlen : regs::reg<0x3808, std::uint32_t, regs::access::rw> {};
  struct tdh : regs::reg<0x3810, std::uint32_t, regs::access::rw> {};
  struct tdt : regs::reg<0x3818, std::uint32_t, regs::access::rw> {};
  struct eiac : regs::reg<0x00dc, std::uint32_t, regs::access::rw> {};
  struct ivar : regs::reg<0x00e4, std::uint32_t, regs::access::rw> {};

  // ICR/IMS causes in MSI-X mode.
  static constexpr std::uint32_t icr_rxq0 = 1u << 20, icr_txq0 = 1u << 22, icr_other = 1u << 24;
  static constexpr std::uint32_t ivar_valid = 0x8, ivar_other_shift = 16;
  static constexpr std::uint32_t ctrl_ext_pba_clr = 1u << 31;
  // Legacy receive write-back (7.1.4.1): status DD and EOP; errors CE, SE, SEQ, CXE and RXE
  // drop the frame (TCPE and IPE, checksum errors, are left to the stack).
  static constexpr std::uint8_t rx_dd = 1u << 0, rx_eop = 1u << 1, rx_error_mask = 0x97;
  // Legacy transmit command (7.2.10.1): EOP, IFCS (append the FCS), RS (report status).
  static constexpr std::uint8_t tx_cmd = (1u << 0) | (1u << 1) | (1u << 3), tx_dd = 1u << 0;

  template <regs::bus B>
  static bool setup_rx(regs::block<B>& r, std::uint64_t base, std::uint16_t n) noexcept {
    r.template write<rdbal>(static_cast<std::uint32_t>(base));
    r.template write<rdbah>(static_cast<std::uint32_t>(base >> 32));
    r.template write<rdlen>(std::uint32_t{n} * desc_bytes);
    r.template write<rdh>(0);
    r.template write<rdt>(0);
    return true;
  }
  template <regs::bus B>
  static bool setup_tx(regs::block<B>& r, std::uint64_t base, std::uint16_t n) noexcept {
    r.template write<tdbal>(static_cast<std::uint32_t>(base));
    r.template write<tdbah>(static_cast<std::uint32_t>(base >> 32));
    r.template write<tdlen>(std::uint32_t{n} * desc_bytes);
    r.template write<tdh>(0);
    r.template write<tdt>(0);
    return true;
  }
  template <regs::bus B>
  static void write_rdt(regs::block<B>& r, std::uint16_t t) noexcept {
    r.template write<rdt>(t);
  }
  template <regs::bus B>
  static void write_tdt(regs::block<B>& r, std::uint16_t t) noexcept {
    r.template write<tdt>(t);
  }
  template <regs::bus B>
  static void mask_interrupts(regs::block<B>& r) noexcept {
    r.template write<reg::imc>(~0u);
  }
  template <regs::bus B>
  static void setup_interrupts(regs::block<B>& r, const nic_config& c) noexcept {
    std::uint32_t ivar_v = 0, causes = 0;
    if (c.rx_vector != no_vector) {
      ivar_v |= c.rx_vector | ivar_valid;
      causes |= icr_rxq0;
    }
    if (c.link_vector != no_vector) {
      ivar_v |= (c.link_vector | ivar_valid) << ivar_other_shift;
      causes |= icr_other | bits::icr_lsc;
    }
    // Transmit completions are reclaimed by polling: TxQ0 has no vector.
    r.template write<ivar>(ivar_v);
    r.template write<eiac>(causes & (icr_rxq0 | icr_other));
    r.template write<reg::ctrl_ext>(r.template read<reg::ctrl_ext>().raw() | ctrl_ext_pba_clr);
    r.template write<reg::icr>(~0u); // nothing stale raises the first message
    if (causes)
      r.template write<reg::ims>(causes);
  }
  template <regs::bus B>
  static void rearm_rx(regs::block<B>& r) noexcept {
    r.template write<reg::ims>(icr_rxq0);
  }
  template <regs::bus B>
  static void ack_link(regs::block<B>& r, const nic_config& c) noexcept {
    r.template write<reg::icr>(bits::icr_lsc | icr_other);
    if (c.link_vector != no_vector)
      r.template write<reg::ims>(icr_other | bits::icr_lsc);
  }

  // Descriptors: buffer address, then length (2), checksum (2), status, errors, special.
  static void post_rx(std::byte* d, std::uint64_t addr) noexcept {
    detail::store64(d, addr);
    detail::store64(d + 8, 0); // status (DD) cleared
  }
  static bool rx_done(const std::byte* d) noexcept { return detail::load8(d + 12) & rx_dd; }
  static rx_writeback read_rx(const std::byte* d) noexcept {
    const std::uint8_t status = detail::load8(d + 12), errors = detail::load8(d + 13);
    return {(status & rx_eop) != 0, (errors & rx_error_mask) != 0, detail::load16(d + 8)};
  }
  // Address, then length, CSO, CMD, status (DD written back), CSS and special.
  static void post_tx(std::byte* d, std::uint64_t addr, std::uint16_t len) noexcept {
    detail::store64(d, addr);
    detail::store64(d + 8, std::uint64_t{len} | (std::uint64_t{tx_cmd} << 24));
  }
  static bool tx_done(const std::byte* d) noexcept { return detail::load8(d + 12) & tx_dd; }
};

inline constexpr std::uint16_t device_82574l = e1000e_chip::pci_device;

// The 82574L driver over bus B (BAR0) and DMA domain Dma.
template <regs::bus B, machine::dma_domain Dma>
using e1000e_device = nic_device<B, Dma, e1000e_chip>;

} // namespace vtr::e1000
