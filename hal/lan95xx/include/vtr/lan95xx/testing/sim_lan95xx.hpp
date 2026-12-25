// A LAN95xx Ethernet function at the USB transfer interface (a usb::testing function, so it runs
// under usb::testing::sim_host and hal/dwc2's register model alike), for the driver's tests and a
// program's own. Not for images. Written from the LAN9500/LAN9500A and LAN9512/LAN9514 datasheets:
//  - the device descriptor 0424:EC00 (the LAN9514's Ethernet function), one configuration
//    with one vendor interface: bulk IN 1, bulk OUT 2, interrupt IN 3;
//  - the vendor register requests (0xA1 read, 0xA0 write, 4 bytes); registers keep what
//    is written except: HW_CFG.LRST and PM_CTRL.PHY_RST clear themselves after
//    `reset_reads` reads (never with `lite_reset_sticks`), INT_STS is write-1-to-clear,
//    MII_ADDR runs the PHY access it is written with (busy clears at once, never with
//    `mii_sticks`), ADDRL/ADDRH hold the EEPROM's address at reset;
//  - the PHY: BMCR's reset clears itself after one read; BMSR's link bit latches low;
//    ADVERTISE as written, the link partner's abilities in `partner`; the interrupt
//    source (29) collects link-down and auto-negotiation-complete events under the mask
//    (30) and is cleared by reading; while it is non-zero, INT_STS.PHY_INT is set;
//  - the interrupt endpoint reports INT_STS (4 bytes) when the bits INT_EP_CTL enables
//    changed since the last report, else NAKs;
//  - bulk IN: with MAC_CR.RXEN, each frame in `to_host` goes as its own transfer: the RX
//    status word, the frame, an FCS and padding to 4 bytes, in packets of the endpoint's
//    size, ending with a short or zero-length packet (without the zero-length packet,
//    `rx_zlp` false, the next frame runs on in the same transfer); `rx_status_errors`
//    frames carry the error summary bit; `raw_to_host` packets go as they are, first;
//  - bulk OUT: a transfer ends at a short packet, a zero-length one included (USB 2.0
//    5.8.3: nothing device-specific), and must be exactly two TX command words and the
//    buffer TX command A describes. Bytes past it are a violation: whether the device
//    would drop them or take them as the next command word is not something this model
//    claims to know (decision 0081), so a driver may not rely on either. With TX_CFG.TX_ON
//    and MAC_CR.TXEN the frame lands in `from_host`, else it is a violation;
//  - halted endpoints (`halted_in`, `halted_out`, `halted_notify`) STALL until the host
//    sends CLEAR_FEATURE(ENDPOINT_HALT) for them (9.4.5);
//  - with `nak_out`, bulk OUT NAKs every packet (a TX path that takes nothing), and with
//    `take_out_packets` N it answers `then_out` to each after the next N. A frame cut short
//    keeps the bytes it has, and the next transfer's are appended to them (so it breaks a
//    rule below), until a Lite Reset or a bus reset: what the hardware does is not
//    documented, and this is the case a driver must assume.
// Anything a driver does that the device would not accept is recorded in `violations`.
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <vector>
#include <vtr/lan95xx/lan95xx.hpp>
#include <vtr/usb/testing/sim_host.hpp>

namespace vtr::lan95xx::testing {

using usb::testing::bytes;
using usb::testing::put;
using usb::testing::reply;

// How the simulated chip is built, and the faults of its start.
struct model_options {
  io::mac_address eeprom_mac{{0x02, 0x76, 0x74, 0x72, 0x95, 0x14}};
  std::uint16_t bulk_packet = 64;
  std::uint16_t partner = phy::adv_all; // the link partner's abilities
  bool cable = true;                    // a link partner at start
  bool lite_reset_sticks = false;
  bool mii_sticks = false;
  int reset_reads = 2;
  bool rx_zlp = true;               // a whole-packet IN transfer ends with a zero-length packet
  std::uint16_t notify_packet = 16; // the interrupt endpoint's wMaxPacketSize
};

// The simulated chip (above): a test plugs it into a simulated controller or hub.
class lan95xx_model : public usb::testing::standard_function {
public:
  using options = model_options;
  explicit lan95xx_model(options chosen = options());

  options o_;
  std::deque<bytes> to_host;     // frames (no FCS) the function will send
  std::deque<bytes> raw_to_host; // transfers sent as they are (one packet each)
  std::vector<bytes> from_host;  // frames the host sent
  std::vector<const char*> violations;
  std::map<std::uint16_t, std::uint32_t> regs;
  std::array<std::uint16_t, 32> phy_regs{};
  unsigned register_reads = 0, register_writes = 0, lite_resets = 0, phy_resets = 0,
           int_reports = 0, zero_length_ends = 0, halts_cleared = 0;
  bool halted_in = false, halted_out = false, halted_notify = false;
  bool nak_out = false;      // bulk OUT NAKs every packet (the TX path wedged), counted
  int take_out_packets = -1; // bulk OUT packets still taken; -1: no limit
  reply then_out = reply::nak;
  unsigned bulk_out_naks = 0;
  int rx_status_errors = 0;     // the next N frames carry the error summary bit
  bool stall_registers = false; // vendor requests stall
  bool short_reads = false;     // register reads answer 2 bytes

  std::uint32_t reg(std::uint16_t offset) const;
  bool rx_on() const;
  bool tx_on() const;
  // Plugs or pulls the cable: the link changes once auto-negotiation runs (at once here).
  void set_cable(bool on);

  reply in(std::uint8_t ep, std::size_t max, bytes& data) override;

  reply out(std::uint8_t ep, std::span<const std::byte> packet) override;

  void on_clear_halt(std::uint8_t ep) override;

  void bus_reset() override;

protected:
  reply class_request(const usb::setup_packet& s, std::span<const std::byte> out,
                      bytes& in) override;

private:
  void build();
  void reset_registers();
  std::uint32_t read_register(std::uint16_t r);
  void write_register(std::uint16_t r, std::uint32_t v);
  void mii(std::uint32_t cmd);
  void update_link();
  bytes wire(const bytes& frame);
  void take_out();

  bytes in_, out_;
  std::size_t in_at_ = 0;
  bool zlp_due_ = false;
  bool link_ = false, latched_low_ = false;
  std::uint32_t reported_ = 0;
  int lrst_reads_ = 0, phy_rst_reads_ = 0;
};

} // namespace vtr::lan95xx::testing

#include <vtr/lan95xx/testing/detail/sim_lan95xx_impl.hpp> // IWYU pragma: export
