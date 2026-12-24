// A LAN95xx Ethernet function at the USB transfer interface (a usb::testing function, so
// it runs under usb::testing::sim_host and hal/dwc2's register model alike), written from
// the LAN9500/LAN9500A and LAN9512/LAN9514 datasheets:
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

class lan95xx_model : public usb::testing::standard_function {
public:
  using options = model_options;
  explicit lan95xx_model(options o = options()) : o_(o) {
    build();
    reset_registers();
  }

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

  std::uint32_t reg(std::uint16_t r) const {
    auto it = regs.find(r);
    return it == regs.end() ? 0 : it->second;
  }
  bool rx_on() const {
    return configuration == 1 && (reg(lan95xx::reg::mac_cr) & bits::mac_cr_rxen);
  }
  bool tx_on() const {
    return configuration == 1 && (reg(lan95xx::reg::tx_cfg) & bits::tx_cfg_on) &&
           (reg(lan95xx::reg::mac_cr) & bits::mac_cr_txen);
  }
  // Plugs or pulls the cable: the link changes once auto-negotiation runs (at once here).
  void set_cable(bool on) {
    o_.cable = on;
    update_link();
  }

  reply in(std::uint8_t ep, std::size_t max, bytes& data) override {
    data.clear();
    if (configuration != 1)
      return reply::stall;
    if ((ep == 1 && halted_in) || (ep == 3 && halted_notify))
      return reply::stall;
    if (ep == 3) {
      const std::uint32_t pending = reg(lan95xx::reg::int_sts) & reg(lan95xx::reg::int_ep_ctl);
      if (pending == 0 || pending == reported_)
        return reply::nak;
      reported_ = pending;
      ++int_reports;
      const std::uint32_t v = reg(lan95xx::reg::int_sts);
      put(data, {v & 0xff, (v >> 8) & 0xff, (v >> 16) & 0xff, v >> 24});
      return reply::ack;
    }
    if (ep != 1)
      return reply::stall;
    if (!raw_to_host.empty()) {
      data = raw_to_host.front();
      raw_to_host.pop_front();
      return reply::ack;
    }
    if (in_.empty()) {
      if (to_host.empty() || !rx_on())
        return reply::nak;
      in_ = wire(to_host.front());
      to_host.pop_front();
      in_at_ = 0;
      zlp_due_ = false;
    }
    const std::size_t n = std::min<std::size_t>({max, o_.bulk_packet, in_.size() - in_at_});
    data.assign(in_.begin() + static_cast<std::ptrdiff_t>(in_at_),
                in_.begin() + static_cast<std::ptrdiff_t>(in_at_ + n));
    in_at_ += n;
    if (in_at_ == in_.size() && (n < o_.bulk_packet || zlp_due_ || !o_.rx_zlp))
      in_.clear();
    else if (in_at_ == in_.size())
      zlp_due_ = true;
    return reply::ack;
  }

  reply out(std::uint8_t ep, std::span<const std::byte> packet) override {
    if (configuration != 1 || ep != 2 || halted_out)
      return reply::stall;
    if (nak_out || (take_out_packets == 0 && then_out == reply::nak)) {
      ++bulk_out_naks;
      return reply::nak;
    }
    if (take_out_packets == 0) {
      halted_out = then_out == reply::stall;
      return then_out;
    }
    if (take_out_packets > 0)
      --take_out_packets;
    if (packet.size() > o_.bulk_packet)
      return reply::error;
    out_.insert(out_.end(), packet.begin(), packet.end());
    if (packet.size() == o_.bulk_packet)
      return reply::ack;
    if (packet.empty())
      ++zero_length_ends;
    take_out();
    out_.clear();
    return reply::ack;
  }

  void on_clear_halt(std::uint8_t ep) override {
    ++halts_cleared;
    if (ep == 0x81)
      halted_in = false;
    else if (ep == 0x02)
      halted_out = false;
    else if (ep == 0x83)
      halted_notify = false;
  }

  void bus_reset() override {
    standard_function::bus_reset();
    reset_registers();
  }

protected:
  reply class_request(const usb::setup_packet& s, std::span<const std::byte> out,
                      bytes& in) override {
    if (stall_registers)
      return reply::stall;
    if (s.request_type == (usb::request_type::in | usb::request_type::vendor) &&
        s.request == request_read && s.length == 4) {
      ++register_reads;
      const std::uint32_t v = read_register(s.index);
      put(in, {v & 0xff, (v >> 8) & 0xff, (v >> 16) & 0xff, v >> 24});
      if (short_reads)
        in.resize(2);
      return reply::ack;
    }
    if (s.request_type == usb::request_type::vendor && s.request == request_write &&
        s.length == 4 && out.size() == 4) {
      ++register_writes;
      std::uint32_t v = 0;
      for (int i = 0; i < 4; ++i)
        v |= std::to_integer<std::uint32_t>(out[i]) << (8 * i);
      write_register(s.index, v);
      return reply::ack;
    }
    violations.push_back("a vendor request that is not a 4-byte register read or write");
    return reply::stall;
  }

private:
  void build() {
    device_descriptor.clear();
    put(device_descriptor, {18, usb::descriptor::device, 0x00, 0x02, 0xff, 0, 0xff, max_packet0,
                            0x24, 0x04, 0x00, 0xec, 0, 1, 0, 0, 0, 1});
    bytes c;
    put(c, {9, usb::descriptor::configuration, 0, 0, 1, 1, 0, 0xe0, 1});
    put(c, {9, usb::descriptor::interface, 0, 0, 3, 0xff, 0, 0xff, 0});
    put(c, {7, usb::descriptor::endpoint, 0x81, 2, static_cast<unsigned>(o_.bulk_packet & 0xff),
            static_cast<unsigned>(o_.bulk_packet >> 8), 0});
    put(c, {7, usb::descriptor::endpoint, 0x02, 2, static_cast<unsigned>(o_.bulk_packet & 0xff),
            static_cast<unsigned>(o_.bulk_packet >> 8), 0});
    put(c, {7, usb::descriptor::endpoint, 0x83, 3, static_cast<unsigned>(o_.notify_packet & 0xff),
            static_cast<unsigned>(o_.notify_packet >> 8), 4});
    c[2] = static_cast<std::byte>(c.size());
    configurations = {c};
    bytes langs;
    put(langs, {4, usb::descriptor::string, 0x09, 0x04});
    strings[0] = langs;
  }
  void reset_registers() {
    regs.clear();
    out_.clear();
    regs[lan95xx::reg::id_rev] = 0xec000002;
    regs[lan95xx::reg::hw_cfg] = bits::hw_cfg_mef | bits::hw_cfg_bce; // to be turned off
    regs[lan95xx::reg::burst_cap] = 0x37;
    const auto& m = o_.eeprom_mac.bytes;
    regs[lan95xx::reg::addrl] = std::uint32_t{m[0]} | std::uint32_t{m[1]} << 8 |
                                std::uint32_t{m[2]} << 16 | std::uint32_t{m[3]} << 24;
    regs[lan95xx::reg::addrh] = std::uint32_t{m[4]} | std::uint32_t{m[5]} << 8;
    phy_regs = {};
    phy_regs[phy::bmcr] = phy::bmcr_anenable;
    phy_regs[phy::bmsr] = 0x7809; // 10/100 capable, auto-negotiation able, extended
    phy_regs[phy::advertise] = phy::adv_all;
    link_ = false;
    latched_low_ = false;
    reported_ = 0;
    lrst_reads_ = phy_rst_reads_ = 0;
  }
  std::uint32_t read_register(std::uint16_t r) {
    if (r == lan95xx::reg::hw_cfg && (reg(r) & bits::hw_cfg_lrst) && !o_.lite_reset_sticks &&
        ++lrst_reads_ > o_.reset_reads) {
      const auto mac_l = reg(lan95xx::reg::addrl), mac_h = reg(lan95xx::reg::addrh);
      reset_registers(); // the Lite Reset: registers to defaults (the EEPROM reloads)
      regs[lan95xx::reg::addrl] = mac_l;
      regs[lan95xx::reg::addrh] = mac_h;
    }
    if (r == lan95xx::reg::pm_ctrl && (reg(r) & bits::pm_ctrl_phy_rst) && !o_.lite_reset_sticks &&
        ++phy_rst_reads_ > o_.reset_reads) {
      regs[r] &= ~bits::pm_ctrl_phy_rst;
      phy_regs[phy::bmcr] = phy::bmcr_anenable;
      phy_regs[phy::advertise] = phy::adv_all;
    }
    return reg(r);
  }
  void write_register(std::uint16_t r, std::uint32_t v) {
    switch (r) {
    case lan95xx::reg::id_rev:
      violations.push_back("a write of ID_REV");
      return;
    case lan95xx::reg::int_sts:
      regs[r] &= ~v;
      if ((regs[r] & reg(lan95xx::reg::int_ep_ctl)) == 0)
        reported_ = 0;
      if (phy_regs[phy::int_src] != 0)
        regs[r] |= bits::int_sts_phy; // the source is still set: the bit comes back
      return;
    case lan95xx::reg::hw_cfg:
      if (v & bits::hw_cfg_lrst) {
        ++lite_resets;
        lrst_reads_ = 0;
      }
      break;
    case lan95xx::reg::pm_ctrl:
      if (v & bits::pm_ctrl_phy_rst) {
        ++phy_resets;
        phy_rst_reads_ = 0;
      }
      break;
    case lan95xx::reg::mii_addr:
      if (reg(r) & bits::mii_busy) {
        violations.push_back("MII_ADDR written while busy");
        return;
      }
      mii(v);
      if (o_.mii_sticks)
        v |= bits::mii_busy;
      else
        v &= ~bits::mii_busy;
      break;
    case lan95xx::reg::tx_cfg:
    case lan95xx::reg::mac_cr:
      if (r == lan95xx::reg::mac_cr && (v & bits::mac_cr_rxen) &&
          (reg(lan95xx::reg::hw_cfg) & bits::hw_cfg_mef))
        violations.push_back("receive on with several frames per transfer (HW_CFG.MEF)");
      break;
    default:
      break;
    }
    regs[r] = v;
  }
  void mii(std::uint32_t cmd) {
    if (!(cmd & bits::mii_busy))
      return;
    const std::uint32_t phy_address = (cmd >> 11) & 0x1f;
    const std::uint8_t index = static_cast<std::uint8_t>((cmd >> 6) & 0x1f);
    if (phy_address != phy::address) {
      regs[lan95xx::reg::mii_data] = 0xffff; // nothing there
      return;
    }
    if (cmd & bits::mii_write) {
      const auto v = static_cast<std::uint16_t>(reg(lan95xx::reg::mii_data));
      if (index == phy::bmcr) {
        phy_regs[phy::bmcr] = v;
        if ((v & phy::bmcr_anrestart) || (v & phy::bmcr_anenable))
          update_link();
      } else if (index != phy::bmsr && index != phy::lpa && index != phy::int_src) {
        phy_regs[index] = v;
      }
      return;
    }
    std::uint16_t v = phy_regs[index];
    if (index == phy::bmcr && (v & phy::bmcr_reset))
      phy_regs[phy::bmcr] = phy::bmcr_anenable; // done after this read
    if (index == phy::bmsr) {
      if (link_ && !latched_low_)
        v |= phy::bmsr_link;
      latched_low_ = false;
    }
    if (index == phy::lpa)
      v = link_ ? o_.partner : 0;
    if (index == phy::int_src) {
      phy_regs[phy::int_src] = 0;
      regs[lan95xx::reg::int_sts] &= ~bits::int_sts_phy;
      reported_ &= ~bits::int_sts_phy;
    }
    regs[lan95xx::reg::mii_data] = v;
  }
  void update_link() {
    const bool up = o_.cable && (phy_regs[phy::bmcr] & phy::bmcr_anenable) &&
                    (phy_regs[phy::bmcr] & phy::bmcr_reset) == 0;
    if (up == link_)
      return;
    link_ = up;
    if (!up)
      latched_low_ = true;
    const std::uint16_t event = up ? phy::int_anegcomplete : phy::int_link_down;
    if (phy_regs[phy::int_mask] & event) {
      phy_regs[phy::int_src] |= event;
      regs[lan95xx::reg::int_sts] |= bits::int_sts_phy;
    }
  }
  bytes wire(const bytes& frame) {
    bytes t;
    std::uint32_t status = static_cast<std::uint32_t>(frame.size() + fcs_bytes) << 16;
    if (rx_status_errors > 0) {
      --rx_status_errors;
      status |= bits::rx_sts_es | 2; // CRC error
    }
    put(t, {status & 0xff, (status >> 8) & 0xff, (status >> 16) & 0xff, status >> 24});
    t.insert(t.end(), frame.begin(), frame.end());
    put(t, {0xde, 0xad, 0xbe, 0xef});
    while (t.size() % 4)
      t.push_back(std::byte{0});
    return t;
  }
  void take_out() {
    if (out_.size() < tx_command_bytes) {
      violations.push_back("a bulk OUT transfer shorter than the TX command words");
      return;
    }
    auto word = [&](std::size_t at) {
      std::uint32_t v = 0;
      for (int i = 0; i < 4; ++i)
        v |= std::to_integer<std::uint32_t>(out_[at + i]) << (8 * i);
      return v;
    };
    const std::uint32_t a = word(0), b = word(4);
    const std::uint32_t size = a & 0x7ff, length = b & 0x7ff;
    if (!(a & bits::tx_cmd_a_first) || !(a & bits::tx_cmd_a_last) || size != length ||
        size + tx_command_bytes > out_.size()) {
      violations.push_back("TX command words that do not describe the transfer");
      return;
    }
    if (out_.size() != size + tx_command_bytes) {
      violations.push_back("bytes in a bulk OUT transfer past the buffer TX command A describes");
      return;
    }
    if (!tx_on()) {
      violations.push_back("a frame sent with the transmitter off");
      return;
    }
    from_host.emplace_back(out_.begin() + tx_command_bytes,
                           out_.begin() + static_cast<std::ptrdiff_t>(tx_command_bytes + size));
  }

  bytes in_, out_;
  std::size_t in_at_ = 0;
  bool zlp_due_ = false;
  bool link_ = false, latched_low_ = false;
  std::uint32_t reported_ = 0;
  int lrst_reads_ = 0, phy_rst_reads_ = 0;
};

} // namespace vtr::lan95xx::testing
