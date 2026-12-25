// The bodies of sim_lan95xx.hpp's functions. Their declarations and contracts are in
// `../sim_lan95xx.hpp`, which includes this file at its end; included first, it includes
// sim_lan95xx.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/lan95xx/testing/sim_lan95xx.hpp> // IWYU pragma: keep

namespace vtr::lan95xx::testing {

inline lan95xx_model::lan95xx_model(options chosen) : o_(chosen) {
  build();
  reset_registers();
}

inline std::uint32_t lan95xx_model::reg(std::uint16_t offset) const {
  auto it = regs.find(offset);
  return it == regs.end() ? 0 : it->second;
}

inline bool lan95xx_model::rx_on() const {
  return configuration == 1 && (reg(lan95xx::reg::mac_cr) & bits::mac_cr_rxen);
}

inline bool lan95xx_model::tx_on() const {
  return configuration == 1 && (reg(lan95xx::reg::tx_cfg) & bits::tx_cfg_on) &&
         (reg(lan95xx::reg::mac_cr) & bits::mac_cr_txen);
}

inline void lan95xx_model::set_cable(bool on) {
  o_.cable = on;
  update_link();
}

inline reply lan95xx_model::in(std::uint8_t ep, std::size_t max, bytes& data) {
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

inline reply lan95xx_model::out(std::uint8_t ep, std::span<const std::byte> packet) {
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

inline void lan95xx_model::on_clear_halt(std::uint8_t ep) {
  ++halts_cleared;
  if (ep == 0x81)
    halted_in = false;
  else if (ep == 0x02)
    halted_out = false;
  else if (ep == 0x83)
    halted_notify = false;
}

inline void lan95xx_model::bus_reset() {
  standard_function::bus_reset();
  reset_registers();
}

inline reply lan95xx_model::class_request(const usb::setup_packet& s,
                                          std::span<const std::byte> out, bytes& in) {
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
  if (s.request_type == usb::request_type::vendor && s.request == request_write && s.length == 4 &&
      out.size() == 4) {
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

inline void lan95xx_model::build() {
  device_descriptor.clear();
  put(device_descriptor, {18, usb::descriptor::device, 0x00, 0x02, 0xff, 0, 0xff, max_packet0, 0x24,
                          0x04, 0x00, 0xec, 0, 1, 0, 0, 0, 1});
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

inline void lan95xx_model::reset_registers() {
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

inline std::uint32_t lan95xx_model::read_register(std::uint16_t r) {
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

inline void lan95xx_model::write_register(std::uint16_t r, std::uint32_t v) {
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

inline void lan95xx_model::mii(std::uint32_t cmd) {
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

inline void lan95xx_model::update_link() {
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

inline bytes lan95xx_model::wire(const bytes& frame) {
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

inline void lan95xx_model::take_out() {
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

} // namespace vtr::lan95xx::testing
