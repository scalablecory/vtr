// The SMSC (Microchip) LAN95xx USB 2.0 to Ethernet controllers (LAN9500, LAN9500A, and the
// LAN9512/LAN9514 hub-plus-Ethernet parts of the Raspberry Pi 1 B+, 2 B and 3 B) as an
// io::packet_device over any usb::host_controller (decision 0081). Written from the
// LAN9500/LAN9500A and LAN9512/LAN9514 datasheets: the vendor register requests, the
// register map, the internal PHY behind the MII management registers, and the bulk frame
// formats.
//
// Registers are 32 bits, little-endian, read and written with vendor control requests
// (bmRequestType 0xC0 and 0x40, bRequest 0xA1 and 0xA0, wIndex the register's address,
// wLength 4). start() brings the controller up as follows:
//  - Lite Reset (HW_CFG.LRST), then a PHY reset (PM_CTRL.PHY_RST), each polled until it
//    clears, at most reset_polls times reset_poll apart;
//  - the MAC address: the one passed, else the one the controller loaded from its EEPROM
//    (ADDRH/ADDRL); a unicast, non-zero address or invalid_argument;
//  - one frame per bulk IN transfer (HW_CFG.MEF and BCE off, BURST_CAP 0), the NAK
//    response for an empty bulk IN (HW_CFG.BIR), no RX data offset;
//  - the PHY: reset (BMCR), advertise 10/100 half and full duplex, link interrupts
//    (link down, auto-negotiation complete), auto-negotiation restarted;
//  - transmit on (TX_CFG.TX_ON, MAC_CR.TXEN), receive on (MAC_CR.RXEN) for directed,
//    broadcast and all multicast frames (MAC_CR.MCPAS), PHY interrupts on the interrupt
//    endpoint (INT_EP_CTL.PHY_INT), and the link state read from BMSR.
//
// Receive: each bulk IN transfer is one frame: a 4-byte RX status word (frame length in
// bits 29:16, FCS included; error summary in bit 15), the frame and its FCS, and up to 3
// bytes of padding. What the device sends is untrusted: a transfer shorter than the status
// word and an Ethernet header, a status with the error summary bit, a length the transfer
// does not hold or longer than max_frame plus the FCS, is dropped and counted, and the
// transfer submitted again; a transfer that fills the request is dropped with everything
// up to the next short packet. The delivered lease holds the frame without its status
// word and FCS.
//
// Transmit: try_transmit puts the two TX command words (8 bytes: the buffer size with the
// first and last segment bits, then the frame length) in front of the frame, in the
// lease's headroom or by moving the frame up, and a pad byte after it when the total is
// a multiple of the packet size (the device takes the length from the command words, so
// no zero-length packet is needed). It fails with message_too_long without room for
// either, and with no_buffer_space when every slot is in flight (counted).
//
// Link (run()): the interrupt endpoint reports INT_STS; on PHY_INT the PHY's interrupt
// source is read (which clears it), then BMSR's link bit, the duplex the link partner and
// this end advertise is set in MAC_CR, and INT_STS.PHY_INT is cleared; if a register
// request of that fails (counted), it is all done again the next period, whether or not
// the device reports again. A change is reported once through link_changed().
#pragma once

#include <array>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/host.hpp>
#include <vtr/usb/usb.hpp>

namespace vtr::lan95xx {

inline constexpr std::uint16_t vendor_smsc = 0x0424;
// The Ethernet functions of the family: LAN9500, LAN9500A, LAN9512/LAN9514, LAN9505(A).
inline constexpr std::uint16_t products[] = {0x9500, 0x9e00, 0xec00, 0x9505, 0x9e01};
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

// What find_function found: the Ethernet function's interface and endpoints.
struct function {
  std::uint8_t configuration = 0;
  std::uint8_t interface = 0;
  usb::endpoint_descriptor bulk_in{}, bulk_out{}, notify{};
};

constexpr bool is_lan95xx(const usb::device_descriptor& d) noexcept {
  if (d.vendor != vendor_smsc)
    return false;
  for (auto p : products)
    if (d.product == p)
      return true;
  return false;
}

// The function in a configuration (read_configuration's bytes) of a device is_lan95xx
// accepts: the first interface with a bulk IN, a bulk OUT and an interrupt IN endpoint.
constexpr std::optional<function> find_function(std::span<const std::byte> config) noexcept {
  const auto head = usb::parse_configuration_header(config);
  if (!head || head->total_length > config.size())
    return std::nullopt;
  config = config.first(head->total_length);
  function f;
  f.configuration = head->value;
  usb::descriptor_walker w(config);
  bool in_iface = false, have_in = false, have_out = false, have_notify = false;
  while (const auto v = w.next()) {
    if (const auto i = usb::parse_interface(*v)) {
      if (in_iface && have_in && have_out && have_notify)
        break;
      in_iface = i->alternate == 0;
      f.interface = i->number;
      have_in = have_out = have_notify = false;
      continue;
    }
    if (!in_iface)
      continue;
    if (const auto e = usb::parse_endpoint(*v)) {
      if (e->type == usb::transfer_type::bulk && e->dir() == usb::direction::in && !have_in) {
        f.bulk_in = *e;
        have_in = true;
      } else if (e->type == usb::transfer_type::bulk && e->dir() == usb::direction::out &&
                 !have_out) {
        f.bulk_out = *e;
        have_out = true;
      } else if (e->type == usb::transfer_type::interrupt && e->dir() == usb::direction::in &&
                 !have_notify) {
        f.notify = *e;
        have_notify = true;
      }
    }
  }
  if (w.malformed() || !in_iface || !have_in || !have_out || !have_notify)
    return std::nullopt;
  if (f.bulk_in.max_packet == 0 || f.bulk_out.max_packet == 0)
    return std::nullopt;
  return f;
}

struct device_stats {
  std::uint64_t rx_frames = 0, tx_frames = 0;
  std::uint64_t tx_full = 0;     // sends refused: every slot in flight
  std::uint64_t tx_errors = 0;   // OUT transfers that failed
  std::uint64_t tx_padded = 0;   // transfers given a pad byte (a multiple of the packet size)
  std::uint64_t rx_errors = 0;   // IN transfers that failed (then the receive fails)
  std::uint64_t rx_runts = 0;    // transfers shorter than a status word and a header
  std::uint64_t rx_bad = 0;      // status with the error summary bit, or a bad length
  std::uint64_t rx_too_long = 0; // transfers that filled the request, dropped
  std::uint64_t rx_trailing = 0; // transfers with bytes past the frame's padding
  std::uint64_t link_changes = 0;
  std::uint64_t notify_errors = 0;   // interrupt reads that failed or were short
  std::uint64_t register_errors = 0; // register requests after start() that failed
  std::uint64_t timer_failures = 0;  // waits that could not be timed
};

template <usb::host_controller H, io::timer_service T, std::size_t Slots = 16>
class device {
  static_assert(Slots >= 1);

public:
  static constexpr std::size_t tx_slots = Slots;

  device(H& h, T& timers) noexcept : h_(&h), timers_(&timers) {
    for (auto& s : tx_)
      s.owner = this;
  }
  device(const device&) = delete;
  device& operator=(const device&) = delete;

  // Brings up function `f` of enumerated device `d` (which, like this object, stays where
  // it is while the device runs). `scratch`: at least 64 bytes, kept for the register
  // requests of run(). `mac`: the address to use (as the Pi firmware gives it in the
  // device tree), or nothing to keep the one the controller loaded. Errors: the
  // requests' (host.hpp); timed_out for a reset that does not finish; io_failure for a
  // register read that returns fewer than 4 bytes; invalid_argument for a scratch lease
  // too small or no usable address.
  task<io::result<void>> start(usb::device& d, const function& f, vtr::lease scratch,
                               io::cancel_token stop,
                               std::optional<io::mac_address> mac = std::nullopt) {
    if (scratch.capacity() < 64)
      co_return std::unexpected(io::error::invalid_argument);
    dev_ = &d;
    f_ = f;
    scratch_ = std::move(scratch);
    scratch_.clear();
    auto c = co_await usb::control(*h_, *timers_, d.ep0, usb::set_configuration(f.configuration),
                                   std::move(scratch_), stop);
    scratch_ = std::move(c.buffer);
    if (!c.status)
      co_return std::unexpected(c.status.error());
    if (auto r = co_await reset_until_clear(reg::hw_cfg, bits::hw_cfg_lrst, stop); !r)
      co_return r;
    if (auto r = co_await reset_until_clear(reg::pm_ctrl, bits::pm_ctrl_phy_rst, stop); !r)
      co_return r;
    // The address.
    if (mac) {
      mac_ = *mac;
    } else {
      auto lo = co_await read(reg::addrl, stop);
      if (!lo)
        co_return std::unexpected(lo.error());
      auto hi = co_await read(reg::addrh, stop);
      if (!hi)
        co_return std::unexpected(hi.error());
      for (int i = 0; i < 4; ++i)
        mac_.bytes[i] = static_cast<std::uint8_t>(*lo >> (8 * i));
      mac_.bytes[4] = static_cast<std::uint8_t>(*hi);
      mac_.bytes[5] = static_cast<std::uint8_t>(*hi >> 8);
    }
    bool zero = true;
    for (auto b : mac_.bytes)
      zero &= b == 0;
    if (zero || (mac_.bytes[0] & 1))
      co_return std::unexpected(io::error::invalid_argument);
    const std::uint32_t addrl = std::uint32_t{mac_.bytes[0]} | std::uint32_t{mac_.bytes[1]} << 8 |
                                std::uint32_t{mac_.bytes[2]} << 16 |
                                std::uint32_t{mac_.bytes[3]} << 24;
    const std::uint32_t addrh = std::uint32_t{mac_.bytes[4]} | std::uint32_t{mac_.bytes[5]} << 8;
    if (auto r = co_await write(reg::addrl, addrl, stop); !r)
      co_return r;
    if (auto r = co_await write(reg::addrh, addrh, stop); !r)
      co_return r;
    // One frame per transfer; NAK an empty bulk IN.
    auto hw = co_await read(reg::hw_cfg, stop);
    if (!hw)
      co_return std::unexpected(hw.error());
    const std::uint32_t hw_cfg = (*hw | bits::hw_cfg_bir) & ~(bits::hw_cfg_mef | bits::hw_cfg_bce);
    for (auto [r, v] :
         {std::pair{reg::hw_cfg, hw_cfg}, std::pair{reg::burst_cap, 0u}, std::pair{reg::rx_cfg, 0u},
          std::pair{reg::int_sts, 0xffffffffu}, std::pair{reg::flow, 0u},
          std::pair{reg::afc_cfg, bits::afc_default}, std::pair{reg::coe_cr, 0u}})
      if (auto w = co_await write(r, v, stop); !w)
        co_return w;
    id_ = 0;
    if (auto id = co_await read(reg::id_rev, stop); id)
      id_ = *id;
    else
      co_return std::unexpected(id.error());
    // The PHY.
    if (auto r = co_await mdio_write(phy::bmcr, phy::bmcr_reset, stop); !r)
      co_return r;
    bool reset_done = false;
    for (int i = 0; i < reset_polls && !reset_done; ++i) {
      if (auto p = co_await io::pause_until(*timers_, timers_->now() + reset_poll, stop); !p)
        co_return std::unexpected(io::error::no_buffer_space);
      auto v = co_await mdio_read(phy::bmcr, stop);
      if (!v)
        co_return std::unexpected(v.error());
      reset_done = (*v & phy::bmcr_reset) == 0;
    }
    if (!reset_done)
      co_return std::unexpected(io::error::timed_out);
    if (auto r = co_await mdio_write(phy::advertise, phy::adv_all, stop); !r)
      co_return r;
    if (auto v = co_await mdio_read(phy::int_src, stop); !v)
      co_return std::unexpected(v.error());
    if (auto r =
            co_await mdio_write(phy::int_mask, phy::int_link_down | phy::int_anegcomplete, stop);
        !r)
      co_return r;
    if (auto r = co_await mdio_write(phy::bmcr, phy::bmcr_anenable | phy::bmcr_anrestart, stop); !r)
      co_return r;
    // The MAC on.
    auto cr = co_await read(reg::mac_cr, stop);
    if (!cr)
      co_return std::unexpected(cr.error());
    mac_cr_ = (*cr & ~(bits::mac_cr_prms | bits::mac_cr_rxall)) | bits::mac_cr_mcpas |
              bits::mac_cr_txen | bits::mac_cr_rxen;
    for (auto [r, v] : {std::pair{reg::mac_cr, mac_cr_}, std::pair{reg::tx_cfg, bits::tx_cfg_on},
                        std::pair{reg::int_ep_ctl, bits::int_ep_phy}})
      if (auto w = co_await write(r, v, stop); !w)
        co_return w;
    in_ = usb::endpoint_pipe(d.address, f.bulk_in, d.speed);
    out_ = usb::endpoint_pipe(d.address, f.bulk_out, d.speed);
    notify_ = usb::endpoint_pipe(d.address, f.notify, d.speed);
    ready_ = true;
    if (auto r = co_await update_link(stop); !r)
      co_return r;
    reported_ = link_up_; // the state at start is not a change
    stats_.link_changes = 0;
    co_return io::result<void>{};
  }

  [[nodiscard]] bool ready() const noexcept { return ready_; }
  [[nodiscard]] io::mac_address mac() const noexcept { return mac_; }
  [[nodiscard]] std::uint32_t chip_id() const noexcept { return id_ >> 16; }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept {
    io::packet_capabilities c;
    c.mtu = max_frame - ethernet_header;
    return c;
  }
  [[nodiscard]] const device_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] bool full_duplex() const noexcept { return (mac_cr_ & bits::mac_cr_fdpx) != 0; }
  // The spare room a receive lease needs: the status word, the longest frame, its FCS
  // and padding, rounded up to whole packets, plus one packet so that a full transfer is
  // always longer than any frame.
  [[nodiscard]] std::uint32_t receive_room() const noexcept {
    const std::uint32_t mps = in_.max_packet == 0 ? 1 : in_.max_packet;
    const std::uint32_t most = rx_status_bytes + max_frame + fcs_bytes + 3;
    return (most + mps - 1) / mps * mps + mps;
  }
  [[nodiscard]] std::size_t tx_in_flight() const noexcept { return busy_slots_; }

  [[nodiscard]] bool link_up() const noexcept { return link_up_; }
  std::optional<bool> link_changed() noexcept {
    if (link_up_ == reported_)
      return std::nullopt;
    reported_ = link_up_;
    return link_up_;
  }

  // Reads the interrupt endpoint until `stop`, acting on PHY interrupts.
  task<void> run(io::cancel_token stop) {
    if (!ready_)
      co_return;
    while (!stop.requested()) {
      auto c = co_await usb::submit(*h_, notify_, notify_buf_.borrow(), stop);
      if (c.status) {
        const auto b = c.buffer.bytes();
        if (b.size() < 4) {
          ++stats_.notify_errors;
        } else {
          std::uint32_t sts = 0;
          for (int i = 0; i < 4; ++i)
            sts |= std::to_integer<std::uint32_t>(b[i]) << (8 * i);
          if (sts & bits::int_sts_phy)
            phy_pending_ = true;
        }
      }
      // A PHY interrupt whose handling failed is handled again every period, whether
      // the device reports it again or not (it may not: the report is of a change).
      if (phy_pending_ && !stop.requested()) {
        // The source first (reading it clears it), then the link, then INT_STS.
        const auto src = co_await mdio_read(phy::int_src, stop);
        bool ok = src.has_value();
        if (ok) {
          const auto l = co_await update_link(stop);
          ok = l.has_value();
        }
        if (ok) {
          const auto c2 = co_await write(reg::int_sts, bits::int_sts_phy, stop);
          ok = c2.has_value();
        }
        if (ok)
          phy_pending_ = false;
        else if (!stop.requested())
          ++stats_.register_errors;
      }
      if (!c.status) {
        const io::error e = c.status.error();
        if (e == io::error::canceled || e == io::error::closed)
          break;
        if (e != io::error::timed_out)
          ++stats_.notify_errors;
      }
      // Failures wait the period too: an endpoint that fails at once is not a spin.
      if (!co_await io::pause_until(*timers_, timers_->now() + notify_period, stop))
        ++stats_.timer_failures;
    }
  }
  time::duration notify_period = time::milliseconds(100);

  // --- packet_device ---------------------------------------------------------------------
  class receive_awaiter {
  public:
    receive_awaiter(device* d, vtr::lease l, io::cancel_token t) noexcept : d_(d) {
      t_.self = this;
      t_.p = &d->in_;
      t_.buffer = std::move(l);
      t_.token = t;
      t_.on_complete = &done;
    }
    receive_awaiter(const receive_awaiter&) = delete;
    receive_awaiter& operator=(const receive_awaiter&) = delete;
    bool await_ready() noexcept {
      if (t_.token.requested()) {
        result_ = std::unexpected(io::error::canceled);
        return true;
      }
      if (!d_->ready_) {
        result_ = std::unexpected(io::error::closed);
        return true;
      }
      if (t_.buffer.empty() || t_.buffer.capacity() < d_->receive_room()) {
        result_ = std::unexpected(io::error::invalid_argument);
        return true;
      }
      t_.buffer.clear();
      return false;
    }
    void await_suspend(std::coroutine_handle<> h) noexcept {
      waiter_ = h;
      d_->h_->submit(t_);
    }
    io::completion<std::size_t> await_resume() noexcept {
      return {std::move(result_), std::move(t_.buffer)};
    }

  private:
    struct node : usb::transfer {
      receive_awaiter* self = nullptr;
    };
    static void done(usb::transfer& t) noexcept {
      auto* a = static_cast<node&>(t).self;
      if (a->d_->take(t)) {
        a->result_ = std::move(t.status);
        a->waiter_.resume();
      } else {
        t.buffer.clear();
        a->d_->h_->submit(t); // dropped: the next transfer
      }
    }
    device* d_;
    node t_{};
    std::coroutine_handle<> waiter_{};
    io::result<std::size_t> result_{std::size_t{0}};
  };
  receive_awaiter receive(vtr::lease l, io::cancel_token t = {}) noexcept {
    return {this, std::move(l), t};
  }

  io::result<void> try_transmit(vtr::lease l) noexcept {
    if (!ready_)
      return std::unexpected(io::error::closed);
    const std::uint32_t n = l.size();
    if (n == 0 || n > max_frame)
      return std::unexpected(io::error::message_too_long);
    const std::uint32_t total = n + tx_command_bytes;
    const bool pad = total % out_.max_packet == 0;
    if (l.headroom() < tx_command_bytes) {
      if (l.capacity() < total + (pad ? 1 : 0))
        return std::unexpected(io::error::message_too_long);
      std::byte* base = l.storage();
      std::memmove(base + tx_command_bytes, l.bytes().data(), n);
      l.set_region(tx_command_bytes, n);
    }
    if (pad && l.tailroom() < 1)
      return std::unexpected(io::error::message_too_long);
    if (busy_slots_ == Slots) {
      ++stats_.tx_full;
      return std::unexpected(io::error::no_buffer_space);
    }
    std::byte* h = l.prepend(tx_command_bytes).data();
    const std::uint32_t a = n | bits::tx_cmd_a_first | bits::tx_cmd_a_last;
    for (int i = 0; i < 4; ++i) {
      h[i] = static_cast<std::byte>(a >> (8 * i));
      h[4 + i] = static_cast<std::byte>(n >> (8 * i));
    }
    if (pad) {
      l.append(1)[0] = std::byte{0};
      ++stats_.tx_padded;
    }
    for (auto& s : tx_) {
      if (s.in_use)
        continue;
      s.in_use = true;
      ++busy_slots_;
      s.p = &out_;
      s.buffer = std::move(l);
      s.token = {};
      s.on_complete = &sent;
      h_->submit(s);
      break;
    }
    ++stats_.tx_frames;
    return {};
  }

private:
  struct tx_slot : usb::transfer {
    device* owner = nullptr;
    bool in_use = false;
  };
  static void sent(usb::transfer& t) noexcept {
    auto& s = static_cast<tx_slot&>(t);
    if (!t.status)
      ++s.owner->stats_.tx_errors;
    t.buffer.reset();
    s.in_use = false;
    --s.owner->busy_slots_;
  }
  // Whether a completed receive transfer is a frame to deliver (or an error to report);
  // false: dropped, submit again. A frame is trimmed to itself.
  bool take(usb::transfer& t) noexcept {
    if (!t.status) {
      if (t.status.error() != io::error::canceled)
        ++stats_.rx_errors;
      return true;
    }
    const std::size_t n = *t.status;
    if (discarding_) { // inside an over-long transfer: up to its short packet
      discarding_ = n == t.requested;
      return false;
    }
    if (n == t.requested) {
      ++stats_.rx_too_long;
      discarding_ = true;
      return false;
    }
    if (n < rx_status_bytes + ethernet_header + fcs_bytes) {
      ++stats_.rx_runts;
      return false;
    }
    const auto b = t.buffer.bytes();
    std::uint32_t status = 0;
    for (int i = 0; i < 4; ++i)
      status |= std::to_integer<std::uint32_t>(b[i]) << (8 * i);
    const auto len = rx_frame_length(status, n - rx_status_bytes);
    if (!len) {
      ++stats_.rx_bad;
      return false;
    }
    const std::size_t used = rx_status_bytes + *len + fcs_bytes;
    if (n > (used + 3) / 4 * 4)
      ++stats_.rx_trailing; // more than padding: another frame, which MEF off rules out
    t.buffer.trim_front(rx_status_bytes);
    t.buffer.trim_back(static_cast<std::uint32_t>(t.buffer.size() - *len));
    t.status = std::size_t{*len};
    ++stats_.rx_frames;
    return true;
  }

  // --- register access -------------------------------------------------------------------
  task<io::result<std::uint32_t>> read(std::uint16_t r, io::cancel_token stop) {
    scratch_.clear();
    const usb::setup_packet s{usb::request_type::in | usb::request_type::vendor, request_read, 0, r,
                              4};
    auto c = co_await usb::control(*h_, *timers_, dev_->ep0, s, std::move(scratch_), stop);
    scratch_ = std::move(c.buffer);
    if (!c.status)
      co_return std::unexpected(c.status.error());
    if (scratch_.size() < 4)
      co_return std::unexpected(io::error::io_failure);
    std::uint32_t v = 0;
    for (int i = 0; i < 4; ++i)
      v |= std::to_integer<std::uint32_t>(scratch_.bytes()[i]) << (8 * i);
    co_return v;
  }
  task<io::result<void>> write(std::uint16_t r, std::uint32_t v, io::cancel_token stop) {
    scratch_.clear();
    std::byte* p = scratch_.append(4).data();
    for (int i = 0; i < 4; ++i)
      p[i] = static_cast<std::byte>(v >> (8 * i));
    const usb::setup_packet s{usb::request_type::vendor, request_write, 0, r, 4};
    auto c = co_await usb::control(*h_, *timers_, dev_->ep0, s, std::move(scratch_), stop);
    scratch_ = std::move(c.buffer);
    if (!c.status)
      co_return std::unexpected(c.status.error());
    co_return io::result<void>{};
  }
  // Sets `bit` of `r` and polls until the device clears it.
  task<io::result<void>> reset_until_clear(std::uint16_t r, std::uint32_t bit,
                                           io::cancel_token stop) {
    auto v = co_await read(r, stop);
    if (!v)
      co_return std::unexpected(v.error());
    if (auto w = co_await write(r, *v | bit, stop); !w)
      co_return w;
    for (int i = 0; i < reset_polls; ++i) {
      if (!co_await io::pause_until(*timers_, timers_->now() + reset_poll, stop))
        co_return std::unexpected(stop.requested() ? io::error::canceled
                                                   : io::error::no_buffer_space);
      v = co_await read(r, stop);
      if (!v)
        co_return std::unexpected(v.error());
      if ((*v & bit) == 0)
        co_return io::result<void>{};
    }
    co_return std::unexpected(io::error::timed_out);
  }
  task<io::result<void>> mii_wait(io::cancel_token stop) {
    for (int i = 0; i < mii_polls; ++i) {
      auto v = co_await read(reg::mii_addr, stop);
      if (!v)
        co_return std::unexpected(v.error());
      if ((*v & bits::mii_busy) == 0)
        co_return io::result<void>{};
    }
    co_return std::unexpected(io::error::timed_out);
  }
  static constexpr std::uint32_t mii_command(std::uint8_t index, bool write) noexcept {
    return phy::address << 11 | std::uint32_t{index} << 6 | (write ? bits::mii_write : 0) |
           bits::mii_busy;
  }
  task<io::result<std::uint16_t>> mdio_read(std::uint8_t index, io::cancel_token stop) {
    if (auto r = co_await mii_wait(stop); !r)
      co_return std::unexpected(r.error());
    if (auto r = co_await write(reg::mii_addr, mii_command(index, false), stop); !r)
      co_return std::unexpected(r.error());
    if (auto r = co_await mii_wait(stop); !r)
      co_return std::unexpected(r.error());
    auto v = co_await read(reg::mii_data, stop);
    if (!v)
      co_return std::unexpected(v.error());
    co_return static_cast<std::uint16_t>(*v);
  }
  task<io::result<void>> mdio_write(std::uint8_t index, std::uint16_t value,
                                    io::cancel_token stop) {
    if (auto r = co_await mii_wait(stop); !r)
      co_return r;
    if (auto r = co_await write(reg::mii_data, value, stop); !r)
      co_return r;
    if (auto r = co_await write(reg::mii_addr, mii_command(index, true), stop); !r)
      co_return r;
    co_return co_await mii_wait(stop);
  }
  // BMSR (read twice: its link bit latches low), and on a link the duplex into MAC_CR.
  task<io::result<void>> update_link(io::cancel_token stop) {
    auto s = co_await mdio_read(phy::bmsr, stop);
    if (s)
      s = co_await mdio_read(phy::bmsr, stop);
    if (!s)
      co_return std::unexpected(s.error());
    const bool up = (*s & phy::bmsr_link) != 0;
    if (up) {
      auto adv = co_await mdio_read(phy::advertise, stop);
      if (!adv)
        co_return std::unexpected(adv.error());
      auto lpa = co_await mdio_read(phy::lpa, stop);
      if (!lpa)
        co_return std::unexpected(lpa.error());
      const std::uint32_t cr = lan95xx::full_duplex(*adv, *lpa) ? mac_cr_ | bits::mac_cr_fdpx
                                                                : mac_cr_ & ~bits::mac_cr_fdpx;
      if (cr != mac_cr_) {
        if (auto w = co_await write(reg::mac_cr, cr, stop); !w)
          co_return w;
        mac_cr_ = cr;
      }
    }
    if (up != link_up_)
      ++stats_.link_changes;
    link_up_ = up;
    co_return io::result<void>{};
  }

  H* h_;
  T* timers_;
  usb::device* dev_ = nullptr;
  function f_{};
  usb::pipe in_{}, out_{}, notify_{};
  std::array<tx_slot, Slots> tx_{};
  std::size_t busy_slots_ = 0;
  vtr::static_storage<64, 8> notify_buf_{};
  vtr::lease scratch_{};
  io::mac_address mac_{};
  std::uint32_t id_ = 0, mac_cr_ = 0;
  device_stats stats_{};
  bool ready_ = false;
  bool link_up_ = false, reported_ = false;
  bool discarding_ = false;
  bool phy_pending_ = false; // a PHY interrupt not yet handled
};

} // namespace vtr::lan95xx
