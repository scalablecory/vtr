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
// word and FCS. A transfer that is a whole number of packets ends with the device's
// zero-length packet; were one missing, the next frame would join the transfer: the first
// frame is still delivered (the rest counted as trailing bytes, and dropped), never a
// misframed one (decision 0081).
//
// Transmit: try_transmit puts the two TX command words (8 bytes: the buffer size with the
// first and last segment bits, then the frame length) in front of the frame, in the
// lease's headroom or by moving the frame up; the transfer is exactly those bytes. When it
// is a whole number of packets, a zero-length packet follows to end it (USB 2.0 5.8.3; no
// pad byte: decision 0081 says why). It fails with message_too_long without room for the
// command words, and with no_buffer_space when the slots it needs (two with the
// zero-length packet) are not free (counted). Each send has a deadline, `tx_limit` from
// try_transmit, as cdc::ecm_device's (decision 0070): a device that NAKs its bulk OUT for
// good (the controller retries NAKs) does not keep the slots. At the deadline the transfer
// is canceled; it completes (counted in tx_timeouts) when the controller has let go of the
// lease, and only then is the slot free. A send canceled after some of its packets moved
// leaves the device inside a frame whose length its TX command words gave; what the
// device makes of the next transfer then is a hardware assumption (README).
//
// Halted endpoints (a STALL, `unsupported`): the endpoint's toggle goes back to DATA0 and
// CLEAR_FEATURE(ENDPOINT_HALT) is sent (USB 2.0 9.4.5): for bulk IN within the receive
// (once; a second STALL fails it), for bulk OUT after the send that stalled (that frame
// is lost, counted), for the interrupt endpoint by run() before its next read.
//
// Stop and disconnect: stop() refuses new sends and receives with closed and cancels the
// device's own transfers (sends, halt clears); receives in flight complete when their
// callers cancel them, and run() ends with its token. idle() says when nothing of the
// device's is left with the host: then the leases are back, and start() may run again. A
// transfer that fails with not_connected (the device is gone) stops the device the same
// way, and gone() says so: later receives fail with not_connected (a receive loop backs
// off and retries), sends with closed.
//
// Recovery after a USB loss (as cdc::ecm_device's, so usb::cdc::ecm_supervisor can keep
// either up): detach() tears the function down (the link goes down, receives fail with
// not_connected from then until the next start, every transfer is canceled) and returns
// once each has completed, or timed_out if not within its limit (call it again). start()
// again brings the function back with the address it had (unless one is passed): the
// stack keeps its own. run() goes on across a loss: while the device is down it reads
// nothing and waits for the next start, one notify_period at a time.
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
#include <vtr/core/panic.hpp>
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

inline constexpr std::uint16_t max_notify_packet = 64; // the interrupt read buffer

// Endpoint sizes the driver can use: bulk endpoints of at least 8 bytes (the TX command
// words; a receive's packets), an interrupt endpoint of 4 (INT_STS) to 64 bytes.
constexpr bool usable(const function& f) noexcept {
  return f.bulk_in.max_packet >= 8 && f.bulk_out.max_packet >= 8 && f.notify.max_packet >= 4 &&
         f.notify.max_packet <= max_notify_packet;
}

// The function in a configuration (read_configuration's bytes) of a device is_lan95xx
// accepts: the first interface with a bulk IN, a bulk OUT and an interrupt IN endpoint,
// of sizes usable() takes.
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
  if (!usable(f))
    return std::nullopt;
  return f;
}

// The function of enumerated device `d` (its first configuration read into `scratch`):
// unsupported for a device is_lan95xx does not take, or a configuration without it; the
// read's errors. The function finder of usb::cdc::hub_path.
struct function_finder {
  using function_type = function;
  template <usb::host_controller H, io::timer_service T>
  static task<io::result<function>> find(H& h, T& timers, usb::device& d, vtr::lease& scratch,
                                         io::cancel_token stop) {
    if (!is_lan95xx(d.descriptor))
      co_return std::unexpected(io::error::unsupported);
    if (auto r = co_await usb::read_configuration(h, timers, d, 0, scratch, stop); !r)
      co_return std::unexpected(r.error());
    const auto f = find_function(scratch.bytes());
    if (!f)
      co_return std::unexpected(io::error::unsupported);
    co_return *f;
  }
};

inline constexpr time::duration detach_limit = time::seconds(1);
inline constexpr time::duration detach_poll = time::milliseconds(1);
// How long a send may wait for the device to take it (device::tx_limit's default; the
// same as cdc::transmit_limit).
inline constexpr time::duration transmit_limit = time::seconds(2);

namespace detail {
// A token canceled when either of two is (run()'s caller's, and the device's stop()).
class either_cancel {
public:
  either_cancel(io::cancel_token a, io::cancel_token b) noexcept {
    a_.self = b_.self = this;
    if (a.requested() || b.requested()) {
      src_.request_cancel();
      return;
    }
    a.register_callback(a_, &fire);
    b.register_callback(b_, &fire);
  }
  either_cancel(const either_cancel&) = delete;
  either_cancel& operator=(const either_cancel&) = delete;
  ~either_cancel() {
    a_.unregister();
    b_.unregister();
  }
  io::cancel_token token() noexcept { return src_.token(); }

private:
  struct hook : io::cancel_registration {
    either_cancel* self = nullptr;
  };
  static void fire(io::cancel_registration* r) noexcept {
    static_cast<hook*>(r)->self->src_.request_cancel();
  }
  io::cancel_source src_;
  hook a_, b_;
};
} // namespace detail

struct device_stats {
  std::uint64_t rx_frames = 0, tx_frames = 0;
  std::uint64_t tx_full = 0;        // sends refused: every slot in flight
  std::uint64_t tx_errors = 0;      // OUT transfers that failed
  std::uint64_t tx_timeouts = 0;    // OUT transfers canceled at their deadline (tx_limit)
  std::uint64_t tx_zero_length = 0; // zero-length packets after a whole-packet transfer
  std::uint64_t halts = 0;          // halted endpoints cleared
  std::uint64_t disconnects = 0;    // transfers that found the device gone
  std::uint64_t detaches = 0;       // detach() tore the running function down
  std::uint64_t rx_errors = 0;      // IN transfers that failed (then the receive fails)
  std::uint64_t rx_runts = 0;       // transfers shorter than a status word and a header
  std::uint64_t rx_bad = 0;         // status with the error summary bit, or a bad length
  std::uint64_t rx_too_long = 0;    // transfers that filled the request, dropped
  std::uint64_t rx_trailing = 0;    // transfers with bytes past the frame's padding
  std::uint64_t link_changes = 0;
  std::uint64_t notify_errors = 0;   // interrupt reads that failed or were short
  std::uint64_t register_errors = 0; // register requests after start() that failed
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
  // device tree), or nothing for the one the controller loaded (again after a start: the
  // one the device had, so the stack's address stays the function's). Errors: the
  // requests' (host.hpp); timed_out for a reset that does not finish; io_failure for a
  // register read that returns fewer than 4 bytes; invalid_argument for a scratch lease
  // too small or no usable address.
  task<io::result<void>> start(usb::device& d, const function& f, vtr::lease scratch,
                               io::cancel_token stop,
                               std::optional<io::mac_address> mac = std::nullopt) {
    if (scratch.capacity() < 64 || !usable(f) || !idle())
      co_return std::unexpected(io::error::invalid_argument);
    ready_ = disconnected_ = discarding_ = phy_pending_ = false;
    stop_src_.reset();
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
    } else if (!started_) {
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
      co_await io::pause_until(*timers_, timers_->now() + reset_poll, stop);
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
    if (auto r = co_await update_link(stop); !r) {
      ready_ = false;
      co_return r;
    }
    if (!started_) {
      reported_ = link_up_; // the state at the first start is not a change
      bounced_ = false;
      stats_.link_changes = 0;
    }
    started_ = true;
    lost_ = false;
    co_return io::result<void>{};
  }

  [[nodiscard]] bool ready() const noexcept { return ready_; }
  // A transfer found the device gone (not_connected); stopped since.
  [[nodiscard]] bool disconnected() const noexcept { return disconnected_; }
  // The same, under ecm_device's name (usb::cdc::ecm_supervisor's check).
  [[nodiscard]] bool gone() const noexcept { return disconnected_; }

  // Tears the function down (after a loss, gone() or the caller's own check): the link
  // goes down, receives fail with not_connected until the next start, and every transfer
  // of the device's (sends, receives, halt clears, the notification read) is canceled.
  // Returns once each has completed (its lease back with its owner), or timed_out if they
  // have not within `limit` (call it again: nothing is reused until they have); a wait
  // that cannot be armed fails with its error. Does nothing before the first start.
  task<io::result<void>> detach(io::cancel_token stop, time::duration limit = detach_limit) {
    if (!started_)
      co_return io::result<void>{};
    if (!lost_) {
      lost_ = true;
      ++stats_.detaches;
      set_link(false);
    }
    this->stop();
    const time::instant give_up = timers_->now() + limit;
    while (!idle() || run_ops_ != 0) {
      if (timers_->now() >= give_up)
        co_return std::unexpected(io::error::timed_out);
      if (auto r = co_await timers_->sleep_until(timers_->now() + detach_poll, stop); !r)
        co_return std::unexpected(r.error());
    }
    co_return io::result<void>{};
  }
  // Nothing of the device's is with the host: every send, receive and halt clear is done.
  [[nodiscard]] bool idle() const noexcept {
    return busy_slots_ == 0 && receives_ == 0 && !out_clearing_;
  }
  // Refuses new sends and receives (closed) and cancels every transfer of the device's,
  // sends, receives and halt clears; the host completes them from its poll(), and idle()
  // says when it has.
  void stop() noexcept {
    ready_ = false;
    stop_src_.request_cancel(); // receives, the notification read, the OUT endpoint's clear
    for (auto& s : tx_) {
      if (s.in_use && !s.cancel.requested()) {
        s.torn = true;
        s.cancel.request_cancel();
      }
    }
  }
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
  // The new state if it changed since the last call. An outage that went down and back up
  // between two calls (a detach, then a start) is reported as down, then up at the next.
  std::optional<bool> link_changed() noexcept {
    if (bounced_) {
      bounced_ = false;
      reported_ = !reported_;
      return reported_;
    }
    if (link_up_ == reported_)
      return std::nullopt;
    reported_ = link_up_;
    return link_up_;
  }

  // Reads the interrupt endpoint until `stop`, acting on PHY interrupts. While the device
  // is down (stopped, gone or detached) it reads nothing and waits for the next start.
  task<void> run(io::cancel_token stop) {
    if (!ready_)
      co_return;
    while (!stop.requested()) {
      if (ready_) {
        ++run_ops_;
        detail::either_cancel cancel(stop, stop_src_.token());
        co_await read_notification(cancel.token());
        --run_ops_;
      }
      // Every pass waits the period: an endpoint that fails at once is not a spin.
      co_await io::pause_until(*timers_, timers_->now() + notify_period, stop);
    }
  }
  time::duration notify_period = time::milliseconds(100);

private:
  // One read of the interrupt endpoint and what it reports, with the requests that follow
  // (the PHY's, a halt's clear); `t` is canceled by run()'s caller or by stop().
  task<void> read_notification(io::cancel_token t) {
    {
      auto c = co_await usb::submit(*h_, notify_, notify_buf_.borrow(), t);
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
      if (!c.status) {
        const io::error e = c.status.error();
        if (e == io::error::canceled || e == io::error::closed || t.requested())
          co_return;
        if (e == io::error::not_connected) {
          lose();
          co_return;
        }
      }
      // A PHY interrupt whose handling failed is handled again every period, whether
      // the device reports it again or not (it may not: the report is of a change).
      if (phy_pending_) {
        // The source first (reading it clears it), then the link, then INT_STS.
        const auto src = co_await mdio_read(phy::int_src, t);
        bool ok = src.has_value();
        if (ok) {
          const auto l = co_await update_link(t);
          ok = l.has_value();
        }
        if (ok) {
          const auto c2 = co_await write(reg::int_sts, bits::int_sts_phy, t);
          ok = c2.has_value();
        }
        if (ok)
          phy_pending_ = false;
        else if (!t.requested())
          ++stats_.register_errors;
      }
      if (!c.status) {
        const io::error e = c.status.error();
        if (e == io::error::unsupported && !t.requested()) { // halted: clear it (9.4.5)
          notify_.toggle = false;
          auto r = co_await usb::control(*h_, *timers_, dev_->ep0,
                                         usb::clear_halt(f_.notify.address), vtr::lease{}, t);
          if (r.status)
            ++stats_.halts;
        }
        if (e != io::error::timed_out)
          ++stats_.notify_errors;
      }
    }
  }

public:
  // --- packet_device ---------------------------------------------------------------------
  class receive_awaiter {
  public:
    // The transfers run under a token canceled by the caller's or by stop().
    receive_awaiter(device* d, vtr::lease l, io::cancel_token t) noexcept
        : d_(d), caller_(t), link_(t) {
      t_.self = this;
      stop_reg_.self = this;
      t_.p = &d->in_;
      t_.buffer = std::move(l);
      t_.token = link_.token();
      t_.on_complete = &done;
    }
    receive_awaiter(const receive_awaiter&) = delete;
    receive_awaiter& operator=(const receive_awaiter&) = delete;
    bool await_ready() noexcept {
      if (caller_.requested()) {
        result_ = std::unexpected(io::error::canceled);
        return true;
      }
      if (!d_->ready_) { // gone or detached: not_connected, so a receive loop retries
        result_ = std::unexpected(d_->down() ? io::error::not_connected : io::error::closed);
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
      ++d_->receives_;
      d_->stop_src_.token().register_callback(stop_reg_, &on_stop);
      d_->h_->submit(t_);
    }
    io::completion<std::size_t> await_resume() noexcept {
      return {std::move(result_), std::move(t_.buffer)};
    }

  private:
    struct node : usb::transfer {
      receive_awaiter* self = nullptr;
    };
    struct stop_registration : io::cancel_registration {
      receive_awaiter* self = nullptr;
    };
    static void on_stop(io::cancel_registration* r) noexcept {
      static_cast<stop_registration*>(r)->self->link_.source().request_cancel();
    }
    // A cancellation the caller did not ask for, of a device gone or detached, is the
    // loss: not_connected (a receive loop backs off and retries, where canceled ends it).
    void complete(io::result<std::size_t> r) noexcept {
      stop_reg_.unregister();
      --d_->receives_;
      if (!r && r.error() == io::error::canceled && !caller_.requested() && d_->down())
        r = std::unexpected(io::error::not_connected);
      result_ = std::move(r);
      waiter_.resume();
    }
    static void done(usb::transfer& t) noexcept {
      auto* a = static_cast<node&>(t).self;
      device& d = *a->d_;
      if (!t.status && t.status.error() == io::error::unsupported && !a->cleared_ &&
          !t.token.requested()) {
        // The bulk IN endpoint is halted: DATA0 next, and CLEAR_FEATURE(ENDPOINT_HALT).
        a->cleared_ = true;
        d.in_.toggle = false;
        a->c_.self = a;
        a->c_.p = &d.dev_->ep0;
        a->c_.setup = usb::clear_halt(d.f_.bulk_in.address);
        a->c_.buffer = vtr::lease{};
        a->c_.token = a->link_.token();
        a->c_.on_complete = &cleared;
        d.h_->submit(a->c_);
        return;
      }
      if (!t.status && t.status.error() == io::error::not_connected)
        d.lose();
      if (d.take(t)) {
        a->complete(std::move(t.status));
      } else if (!d.ready_ || t.token.requested()) { // stopped while a frame was dropped
        t.buffer.clear();
        a->complete(std::unexpected(t.token.requested() ? io::error::canceled
                                    : d.down()          ? io::error::not_connected
                                                        : io::error::closed));
      } else {
        t.buffer.clear();
        d.h_->submit(t); // dropped: the next transfer
      }
    }
    static void cleared(usb::transfer& t) noexcept {
      auto* a = static_cast<node&>(t).self;
      device& d = *a->d_;
      if (!t.status) { // the clear failed: so does the receive
        if (t.status.error() == io::error::not_connected)
          d.lose();
        else if (t.status.error() != io::error::canceled)
          ++d.stats_.rx_errors;
        a->complete(std::move(t.status));
        return;
      }
      ++d.stats_.halts;
      a->t_.buffer.clear();
      d.h_->submit(a->t_);
    }
    device* d_;
    io::cancel_token caller_;
    io::linked_cancel_source link_;
    stop_registration stop_reg_{};
    node t_{};
    node c_{}; // the CLEAR_FEATURE(ENDPOINT_HALT) of a stalled receive
    bool cleared_ = false;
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
    const bool zlp = total % out_.max_packet == 0;
    if (l.headroom() < tx_command_bytes) {
      if (l.capacity() < total)
        return std::unexpected(io::error::message_too_long);
      std::byte* base = l.storage();
      std::memmove(base + tx_command_bytes, l.bytes().data(), n);
      l.set_region(tx_command_bytes, n);
    }
    const std::size_t need = zlp ? 2 : 1;
    if (Slots - busy_slots_ < need) {
      ++stats_.tx_full;
      return std::unexpected(io::error::no_buffer_space);
    }
    std::byte* h = l.prepend(tx_command_bytes).data();
    const std::uint32_t a = n | bits::tx_cmd_a_first | bits::tx_cmd_a_last;
    for (int i = 0; i < 4; ++i) {
      h[i] = static_cast<std::byte>(a >> (8 * i));
      h[4 + i] = static_cast<std::byte>(n >> (8 * i));
    }
    tx_slot& frame = reserve();
    tx_slot* zero = zlp ? &reserve() : nullptr;
    launch(frame, std::move(l));
    if (zero != nullptr) {
      ++stats_.tx_zero_length;
      launch(*zero, vtr::lease::borrow(std::span<std::byte>(zero->zero)));
    }
    ++stats_.tx_frames;
    return {};
  }
  // How long a send may wait for the device (from try_transmit to its completion).
  time::duration tx_limit = transmit_limit;

private:
  // A send in flight: the transfer, its own cancel source (its deadline's, or stop()'s)
  // and its deadline. in_use from reserve() to the terminal completion (sent()).
  struct tx_slot : usb::transfer {
    device* owner = nullptr;
    bool in_use = false;
    bool torn = false; // canceled by stop() (or detach, or a loss), not by its deadline
    io::cancel_source cancel;
    std::optional<typename T::deadline> deadline; // armed while in use (sends only)
    alignas(8) std::byte zero[8]{};               // a zero-length packet's (empty) buffer
  };
  // A free slot (the caller checked there is one), taken, with its deadline armed.
  tx_slot& reserve() noexcept {
    for (auto& s : tx_) {
      if (s.in_use)
        continue;
      s.in_use = true;
      ++busy_slots_;
      s.torn = false;
      s.cancel.reset();
      s.deadline.emplace(*timers_, s.cancel, timers_->now() + tx_limit);
      return s;
    }
    VTR_ASSERT(false); // unreachable: try_transmit counted the free slots
    return tx_.front();
  }
  void launch(tx_slot& s, vtr::lease l) noexcept {
    s.p = &out_;
    s.buffer = std::move(l);
    s.token = s.cancel.token();
    s.on_complete = &sent;
    h_->submit(s);
  }
  static void sent(usb::transfer& t) noexcept {
    auto& s = static_cast<tx_slot&>(t);
    device& d = *s.owner;
    s.deadline.reset();
    if (!t.status) {
      const io::error e = t.status.error();
      if (e == io::error::canceled) {
        // Its deadline (the device did not take it in tx_limit), or stop().
        if (!s.torn)
          ++d.stats_.tx_timeouts;
      } else {
        ++d.stats_.tx_errors;
      }
      if (e == io::error::not_connected) {
        d.lose();
      } else if (e == io::error::unsupported && !d.out_clearing_ && d.ready_) {
        // The bulk OUT endpoint is halted: no packet of this send moved, so DATA0 is next
        // for every send from here on; and CLEAR_FEATURE(ENDPOINT_HALT).
        d.out_clearing_ = true;
        d.out_.toggle = false;
        d.clear_out_.owner = &d;
        d.clear_out_.p = &d.dev_->ep0;
        d.clear_out_.setup = usb::clear_halt(d.f_.bulk_out.address);
        d.clear_out_.buffer = vtr::lease{};
        d.clear_out_.token = d.stop_src_.token();
        d.clear_out_.on_complete = &out_cleared;
        d.h_->submit(d.clear_out_);
      }
    }
    t.buffer.reset(); // the terminal completion: the lease goes back, the slot is free
    s.in_use = false;
    --d.busy_slots_;
  }
  static void out_cleared(usb::transfer& t) noexcept {
    auto& d = *static_cast<tx_slot&>(t).owner;
    d.out_clearing_ = false;
    if (t.status)
      ++d.stats_.halts;
    else if (t.status.error() == io::error::not_connected)
      d.lose();
  }
  // The device is gone: stopped, and said so (gone()).
  void lose() noexcept {
    if (disconnected_)
      return;
    disconnected_ = true;
    ++stats_.disconnects;
    stop();
  }
  // Gone or detached: receives fail with not_connected until the next start.
  [[nodiscard]] bool down() const noexcept { return disconnected_ || lost_; }
  void set_link(bool up) noexcept {
    if (up == link_up_)
      return;
    ++stats_.link_changes;
    link_up_ = up;
    if (link_up_ == reported_)
      bounced_ = true; // back where link_changed() last left it: the outage still reported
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
      co_await io::pause_until(*timers_, timers_->now() + reset_poll, stop);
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
    set_link(up);
    co_return io::result<void>{};
  }

  H* h_;
  T* timers_;
  usb::device* dev_ = nullptr;
  function f_{};
  usb::pipe in_{}, out_{}, notify_{};
  std::array<tx_slot, Slots> tx_{};
  tx_slot clear_out_{}; // the CLEAR_FEATURE(ENDPOINT_HALT) of a stalled send
  std::size_t busy_slots_ = 0, receives_ = 0;
  std::size_t run_ops_ = 0;    // run()'s read and the requests after it, in flight
  io::cancel_source stop_src_; // stop(): cancels the device's transfers
  vtr::static_storage<64, 8> notify_buf_{};
  vtr::lease scratch_{};
  io::mac_address mac_{};
  std::uint32_t id_ = 0, mac_cr_ = 0;
  device_stats stats_{};
  bool ready_ = false;
  bool link_up_ = false, reported_ = false;
  bool discarding_ = false;
  bool phy_pending_ = false; // a PHY interrupt not yet handled
  bool disconnected_ = false, out_clearing_ = false;
  bool started_ = false; // start() succeeded once: a restart keeps the address
  bool lost_ = false;    // detached: receives fail with not_connected until a start
  bool bounced_ = false; // the link went and came back since link_changed() last reported
};

} // namespace vtr::lan95xx
