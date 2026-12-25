// Intel 82576 (QEMU's `igb`), from the 82576 GbE Controller Datasheet: queue 0 with
// advanced descriptors (7.1.5 one-buffer receive, 7.2.2.3 transmit data), SRRCTL buffer size
// (8.10.2), the queue enable bits polled until they read back (4.5.9, 4.5.10), MSI-X mode
// (GPIE.Multiple_MSIX, 8.8.13) with IVAR0 for queue 0's receive cause and IVAR_MISC for
// the other causes (8.8.15, 8.8.16), EIAC clearing EICR when the message is sent (8.8.11).
// EIMS is not auto-masked (GPIE.EIAME clear), so nothing is re-armed. A software reset
// leaves the link down: init restarts auto-negotiation through MDIC.
#pragma once

#include <vtr/e1000/nic.hpp>

namespace vtr::e1000 {

struct igb_chip {
  static constexpr std::uint16_t pci_device = 0x10c9;
  static constexpr std::uint16_t msix_vectors = 10; // the physical function's (8.2: 25 shared)
  static constexpr bool restart_autoneg = true;

  struct rdbal : regs::reg<0xc000, std::uint32_t, regs::access::rw> {};
  struct rdbah : regs::reg<0xc004, std::uint32_t, regs::access::rw> {};
  struct rdlen : regs::reg<0xc008, std::uint32_t, regs::access::rw> {};
  struct srrctl : regs::reg<0xc00c, std::uint32_t, regs::access::rw> {};
  struct rdh : regs::reg<0xc010, std::uint32_t, regs::access::rw> {};
  struct rdt : regs::reg<0xc018, std::uint32_t, regs::access::rw> {};
  struct rxdctl : regs::reg<0xc028, std::uint32_t, regs::access::rw> {};
  struct tdbal : regs::reg<0xe000, std::uint32_t, regs::access::rw> {};
  struct tdbah : regs::reg<0xe004, std::uint32_t, regs::access::rw> {};
  struct tdlen : regs::reg<0xe008, std::uint32_t, regs::access::rw> {};
  struct tdh : regs::reg<0xe010, std::uint32_t, regs::access::rw> {};
  struct tdt : regs::reg<0xe018, std::uint32_t, regs::access::rw> {};
  struct txdctl : regs::reg<0xe028, std::uint32_t, regs::access::rw> {};
  struct gpie : regs::reg<0x1514, std::uint32_t, regs::access::rw> {};
  struct eims : regs::reg<0x1524, std::uint32_t, regs::access::w1s> {};
  struct eimc : regs::reg<0x1528, std::uint32_t, regs::access::wo> {};
  struct eiac : regs::reg<0x152c, std::uint32_t, regs::access::rw> {};
  struct eicr : regs::reg<0x1580, std::uint32_t, regs::access::w1c> {};
  struct ivar0 : regs::reg<0x1700, std::uint32_t, regs::access::rw> {};
  struct ivar_misc : regs::reg<0x1740, std::uint32_t, regs::access::rw> {};

  static constexpr std::uint32_t gpie_msix_mode = 1u << 4, gpie_pba = 1u << 31;
  static constexpr std::uint32_t ivar_valid = 0x80, ivar_other_shift = 8;
  // One buffer per descriptor (DESCTYPE 001), 2 KiB (BSIZEPACKET in KiB), drop when the
  // ring is empty rather than stall the shared packet buffer.
  static constexpr std::uint32_t srrctl_value = 2u | (1u << 25) | (1u << 31);
  static constexpr std::uint32_t queue_enable = 1u << 25;
  // Advanced receive write-back (7.1.5.2): extended status DD and EOP; errors CE, SE, SEQ,
  // CXE and RXE drop the frame (L4E and IPE, checksum errors, are left to the stack).
  static constexpr std::uint32_t rx_dd = 1u << 0, rx_eop = 1u << 1, rx_error_mask = 0x97000000u;
  // Advanced transmit data descriptor (7.2.2.3): DTYP data, DCMD EOP, IFCS, RS, DEXT.
  static constexpr std::uint32_t tx_dtyp_data = 3u << 20, tx_eop = 1u << 24, tx_ifcs = 1u << 25,
                                 tx_rs = 1u << 27, tx_dext = 1u << 29, tx_paylen_shift = 14;
  static constexpr std::uint32_t tx_dd = 1u << 0;

  template <regs::bus B, class R>
  static bool enable_queue(regs::block<B>& r) noexcept {
    r.template write<R>(r.template read<R>().raw() | queue_enable);
    for (std::uint32_t i = 0; i < queue_enable_polls; ++i)
      if (r.template read<R>().raw() & queue_enable)
        return true;
    return false;
  }
  template <regs::bus B>
  static bool setup_rx(regs::block<B>& r, std::uint64_t base, std::uint16_t n) noexcept {
    r.template write<rxdctl>(r.template read<rxdctl>().raw() & ~queue_enable);
    r.template write<rdbal>(static_cast<std::uint32_t>(base));
    r.template write<rdbah>(static_cast<std::uint32_t>(base >> 32));
    r.template write<rdlen>(std::uint32_t{n} * desc_bytes);
    r.template write<srrctl>(srrctl_value);
    r.template write<rdh>(0);
    r.template write<rdt>(0);
    return enable_queue<B, rxdctl>(r);
  }
  template <regs::bus B>
  static bool setup_tx(regs::block<B>& r, std::uint64_t base, std::uint16_t n) noexcept {
    r.template write<txdctl>(r.template read<txdctl>().raw() & ~queue_enable);
    r.template write<tdbal>(static_cast<std::uint32_t>(base));
    r.template write<tdbah>(static_cast<std::uint32_t>(base >> 32));
    r.template write<tdlen>(std::uint32_t{n} * desc_bytes);
    r.template write<tdh>(0);
    r.template write<tdt>(0);
    // WTHRESH 0: every descriptor with RS is written back as it completes.
    return enable_queue<B, txdctl>(r);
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
    r.template write<eimc>(~0u);
  }
  template <regs::bus B>
  static void setup_interrupts(regs::block<B>& r, const nic_config& c) noexcept {
    std::uint32_t vectors = 0;
    r.template write<gpie>(gpie_msix_mode | gpie_pba);
    if (c.rx_vector != no_vector) {
      // Receive queue 0's entry (bits 7:0); transmit queue 0's (15:8) stays invalid.
      r.template write<ivar0>(c.rx_vector | ivar_valid);
      vectors |= 1u << c.rx_vector;
    } else {
      r.template write<ivar0>(0);
    }
    if (c.link_vector != no_vector) {
      r.template write<ivar_misc>((c.link_vector | ivar_valid) << ivar_other_shift);
      vectors |= 1u << c.link_vector;
    } else {
      r.template write<ivar_misc>(0);
    }
    r.template write<eiac>(vectors);
    r.template write<reg::icr>(~0u);
    r.template write<eicr>(~0u);
    if (c.link_vector != no_vector)
      r.template write<reg::ims>(bits::icr_lsc);
    if (vectors)
      r.template write<eims>(vectors);
  }
  template <regs::bus B>
  static void rearm_rx(regs::block<B>&) noexcept {}
  template <regs::bus B>
  static void ack_link(regs::block<B>& r, const nic_config&) noexcept {
    r.template write<reg::icr>(bits::icr_lsc);
  }

  // Read format: packet buffer address, header buffer address (0: one buffer). The
  // write-back overwrites both; DD lies in the second quadword, cleared by the post.
  static void post_rx(std::byte* d, std::uint64_t addr) noexcept {
    detail::store64(d, addr);
    detail::store64(d + 8, 0);
  }
  static bool rx_done(const std::byte* d) noexcept { return detail::load32(d + 8) & rx_dd; }
  static rx_writeback read_rx(const std::byte* d) noexcept {
    const std::uint32_t se = detail::load32(d + 8);
    return {(se & rx_eop) != 0, (se & rx_error_mask) != 0, detail::load16(d + 12)};
  }
  // Address, then cmd_type_len and olinfo_status (PAYLEN: the frame's length); the
  // write-back sets DD in the last dword.
  static void post_tx(std::byte* d, std::uint64_t addr, std::uint16_t len) noexcept {
    detail::store64(d, addr);
    detail::store32(d + 8, len | tx_dtyp_data | tx_eop | tx_ifcs | tx_rs | tx_dext);
    detail::store32(d + 12, std::uint32_t{len} << tx_paylen_shift);
  }
  static bool tx_done(const std::byte* d) noexcept { return detail::load32(d + 12) & tx_dd; }
};

inline constexpr std::uint16_t device_82576 = igb_chip::pci_device;

// The 82576 driver over bus B (BAR0) and DMA domain Dma.
template <regs::bus B, machine::dma_domain Dma>
using igb_device = nic_device<B, Dma, igb_chip>;

} // namespace vtr::e1000
