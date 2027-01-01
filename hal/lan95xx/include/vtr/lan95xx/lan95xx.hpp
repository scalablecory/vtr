// The SMSC (Microchip) LAN95xx USB 2.0 to Ethernet controllers (LAN9500, LAN9500A, and the
// LAN9512/LAN9514 hub-plus-Ethernet parts of the Raspberry Pi 1 B+, 2 B and 3 B) as an
// io::packet_device over any usb::host_controller (decision 0081). Written from the
// LAN9500/LAN9500A and LAN9512/LAN9514 datasheets: the vendor register requests, the
// register map, the internal PHY behind the MII management registers, and the bulk frame
// formats. The register map and frame constants are in registers.hpp, finding the function
// in a configuration in function.hpp; this header includes both.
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
// misframed one (decision 0081). A receive that is canceled or fails inside a frame loses
// that frame: its rest, up to the next short packet, is dropped by the next receive.
//
// Transmit: try_transmit puts the two TX command words (8 bytes: the buffer size with the
// first and last segment bits, then the frame length) in front of the frame, in the
// lease's headroom or by moving the frame up; the transfer is exactly those bytes. When it
// is a whole number of packets, a zero-length packet follows to end it (USB 2.0 5.8.3; no
// pad byte: decision 0081 says why). no_buffer_space when the slots it needs (two with
// the zero-length packet) are not free (counted). Each send has a deadline, `tx_limit` from
// try_transmit, as cdc::ecm_device's (decision 0070): a device that NAKs its bulk OUT for
// good (the controller retries NAKs) does not keep the slots. At the deadline the transfer
// is canceled; it completes (counted in tx_timeouts) when the controller has let go of the
// lease, and only then is the slot free.
//
// A send that ends short, by its deadline, a STALL or a bus error, may leave the device
// inside a frame whose length its TX command words gave, and the next transfer's bytes
// would then be taken as the rest of it. Unless the controller knows that the device took
// nothing (usb::transfer::untouched) and no zero-length packet was still due, the driver
// assumes that, counts it (tx_cut) and stops the device as if it were gone, so that a
// supervisor detaches and starts it (start()'s Lite Reset ends the frame). Nothing waiting
// behind the cut send reaches the device: a failed transfer keeps its pipe until stop() has
// canceled the rest.
//
// Halted endpoints (a STALL, `unsupported`): the endpoint's toggle goes back to DATA0 and
// CLEAR_FEATURE(ENDPOINT_HALT) is sent (USB 2.0 9.4.5): for bulk IN within the receive
// (once; a second STALL fails it), for bulk OUT after a send that stalled at its start (that
// frame is lost, counted), for the interrupt endpoint by run() before its next read.
//
// Stop and disconnect: stop() refuses new sends and receives (closed) and cancels the
// device's own transfers (sends, halt clears); receives in flight complete when their
// callers cancel them, and run() ends with its token. idle() says when nothing of the
// device's is left with the host: then the leases are back, and start() may run again. A
// transfer that fails with not_connected stops the device the same way, and gone() says
// so; later sends and receives fail with not_connected, as those before the first start do.
// What throws: README, Errors.
//
// Recovery after a USB loss (as cdc::ecm_device's, so usb::cdc::ecm_supervisor can keep
// either up): detach() tears the function down (the link goes down, sends and receives
// fail with not_connected until the next start, every transfer is canceled) and returns
// once each has completed, or timed_out if not within its limit (call it again). start()
// brings it back with the address it had (unless one is passed). run() goes on across a
// loss, reading nothing while the device is down, one notify_period at a time; and across a
// coroutine frame that is refused, counted in no_memory: what it was for is done again a
// period later.
//
// Link (run()): the interrupt endpoint reports INT_STS; on PHY_INT the PHY's interrupt
// source is read (which clears it), then BMSR's link bit, the duplex the link partner and
// this end advertise is set in MAC_CR, and INT_STS.PHY_INT is cleared; if a register
// request of that fails (counted), it is all done again the next period, whether or not
// the device reports again. A change is reported once through link_changed().
//
// The member functions' bodies are in detail/lan95xx_impl.hpp, included at the end.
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
#include <vtr/io/packet.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/lan95xx/function.hpp>
#include <vtr/lan95xx/registers.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/host.hpp>
#include <vtr/usb/usb.hpp>

namespace vtr::lan95xx {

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
  std::uint64_t tx_cut = 0;         // sends cut inside their frame: the device stopped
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
  std::uint64_t no_memory = 0;       // run() was refused a coroutine frame (tried again later)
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
  // Not before idle(): after stop() or detach().
  ~device() {
    if (!idle()) [[unlikely]]
      vtr::panic("lan95xx: a device was destroyed while a transfer ran (await detach() first)");
  }

  // Brings up function `f` of enumerated device `d` (which, like this object, stays where
  // it is while the device runs). `scratch`: at least 64 bytes, kept for the register
  // requests of run(). `mac`: the address to use, as with use_address(), or nothing for
  // the one given before, or else the one the controller loaded (again after a start: the
  // one the device had, so the stack's address stays the function's). Errors: the
  // requests' (host.hpp); timed_out for a reset that does not finish; io_failure for a
  // register read that returns fewer than 4 bytes; invalid_argument for a scratch lease
  // too small or no usable address.
  [[gnu::noinline]] task<io::result<void>> start(usb::device& d, const function& f,
                                                 vtr::lease scratch, io::cancel_token stop,
                                                 std::optional<io::mac_address> mac = std::nullopt);
  // The address for each start() from the next on, also after one that failed. A Raspberry
  // Pi's chip has none of its own (no EEPROM): the firmware writes the board's into the
  // device tree. Not while the device runs.
  void use_address(io::mac_address mac) noexcept {
    mac_ = mac;
    given_ = true;
  }

  [[nodiscard]] bool ready() const noexcept { return ready_; }
  // A transfer found the device gone (not_connected), or a send was cut inside its frame
  // (stats().tx_cut); stopped since, until the next start().
  [[nodiscard]] bool disconnected() const noexcept { return disconnected_; }
  // The same, under ecm_device's name (usb::cdc::ecm_supervisor's check).
  [[nodiscard]] bool gone() const noexcept { return disconnected_; }

  // Tears the function down (after a loss, gone() or the caller's own check): the link
  // goes down, receives fail with not_connected until the next start, and every transfer
  // of the device's (sends, receives, halt clears, the notification read) is canceled.
  // Returns once each has completed (its lease back with its owner), or timed_out if they
  // have not within `limit` (call it again: nothing is reused until they have); a wait
  // that cannot be armed fails with its error. Does nothing before the first start.
  task<io::result<void>> detach(io::cancel_token stop, time::duration limit = detach_limit);
  // Nothing of the device's is with the host: every send, receive and halt clear is done, and
  // run()'s read and register requests.
  [[nodiscard]] bool idle() const noexcept {
    return busy_slots_ == 0 && receives_ == 0 && !out_clearing_ && run_ops_ == 0;
  }
  // Refuses new sends and receives (closed) and cancels every transfer of the device's,
  // sends, receives and halt clears; the host completes them from its poll(), and idle()
  // says when it has.
  void stop() noexcept;
  [[nodiscard]] io::mac_address mac() const noexcept { return mac_; }
  [[nodiscard]] std::uint32_t chip_id() const noexcept { return id_ >> 16; }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept;
  [[nodiscard]] const device_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] bool full_duplex() const noexcept { return (mac_cr_ & bits::mac_cr_fdpx) != 0; }
  // The spare room a receive lease needs: the status word, the longest frame, its FCS
  // and padding, rounded up to whole packets, plus one packet so that a full transfer is
  // always longer than any frame.
  [[nodiscard]] std::uint32_t receive_room() const noexcept;
  [[nodiscard]] std::size_t tx_in_flight() const noexcept { return busy_slots_; }
  // io::bounded_packet_device, for frames of one transfer each. One whose length is a multiple of
  // the endpoint's packets takes two, and can be refused.
  [[nodiscard]] bool has_room(std::size_t frames) const noexcept {
    return !ready_ || busy_slots_ + frames <= Slots;
  }

  [[nodiscard]] bool link_up() const noexcept { return link_up_; }
  // The new state if it changed since the last call. An outage that went down and back up
  // between two calls (a detach, then a start) is reported as down, then up at the next.
  std::optional<bool> link_changed() noexcept;

  // Reads the interrupt endpoint until `stop`, acting on PHY interrupts. While the device
  // is down (not started yet, stopped, gone or detached) it reads nothing and waits for the
  // next start.
  task<void> run(io::cancel_token stop);
  time::duration notify_period = time::milliseconds(100);

private:
  // What a read of the interrupt endpoint brought, counted; whether the endpoint is halted.
  bool take_notification(const io::completion<std::size_t>& c) noexcept;
  // The requests that follow it. `t` is canceled by run()'s caller or by stop(). They and the
  // register accesses are noinline, so that each takes its coroutine frame only while it runs:
  // Clang otherwise makes it a part of the caller's (coro's VTR_CORO_AWAIT_ELIDABLE).
  [[gnu::noinline]] task<void> handle_phy(io::cancel_token t);
  [[gnu::noinline]] task<void> clear_notify_halt(io::cancel_token t);

public:
  // --- packet_device ---------------------------------------------------------------------
  class receive_awaiter {
  public:
    // The transfers run under a token canceled by the caller's or by stop().
    receive_awaiter(device* d, vtr::lease l, io::cancel_token t) noexcept;
    receive_awaiter(const receive_awaiter&) = delete;
    receive_awaiter& operator=(const receive_awaiter&) = delete;
    bool await_ready() noexcept;
    void await_suspend(std::coroutine_handle<> h) noexcept;
    io::completion<std::size_t> await_resume(); // a second STALL: the device's io_failure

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
    void complete(io::result<std::size_t> r) noexcept;
    static void done(usb::transfer& t) noexcept;
    static void cleared(usb::transfer& t) noexcept;
    device* d_;
    io::cancel_token caller_;
    io::linked_cancel_source link_;
    stop_registration stop_reg_{};
    node t_{};
    node c_{}; // the CLEAR_FEATURE(ENDPOINT_HALT) of a stalled receive
    bool cleared_ = false;
    usb::transfer_waiter waiter_; // panics when the coroutine is destroyed before complete()
    io::result<std::size_t> result_{std::size_t{0}};
  };
  receive_awaiter receive(vtr::lease l, io::cancel_token t = {}) noexcept {
    return {this, std::move(l), t};
  }

  io::outcome<void> try_transmit(vtr::lease l); // throws: README, Errors
  // How long a send may wait for the device (from try_transmit to its completion).
  time::duration tx_limit = transmit_limit;

private:
  // A send in flight: the transfer, its own cancel source (its deadline's, or stop()'s)
  // and its deadline. in_use from reserve() to the terminal completion (sent()).
  struct tx_slot : usb::transfer {
    device* owner = nullptr;
    bool in_use = false;
    bool torn = false; // canceled by the driver (stop(), its frame lost), not its deadline
    bool due = false;  // a zero-length packet whose frame the device has taken
    io::cancel_source cancel;
    std::optional<typename T::deadline> deadline; // armed while in use (sends only)
    // A whole-packet frame's zero-length packet, and that one's frame: each set only while
    // both are in use.
    tx_slot* end = nullptr;
    tx_slot* frame = nullptr;
    alignas(8) std::byte zero[8]{}; // a zero-length packet's (empty) buffer
  };
  // A free slot (the caller checked there is one), taken, with its deadline armed.
  tx_slot& reserve() noexcept;
  void launch(tx_slot& s, vtr::lease buffer) noexcept;
  static void sent(usb::transfer& t) noexcept;
  // A send ended with an error; `end`: its zero-length packet, if that still waits.
  void send_failed(const tx_slot& failed, tx_slot* end) noexcept;
  static void out_cleared(usb::transfer& t) noexcept;
  // The device is gone: stopped, and said so (gone()).
  void lose() noexcept;
  // A send ended with the device perhaps inside its frame: as lose(), for a restart.
  void cut() noexcept;
  // Not started, gone or detached: receives fail with not_connected until the next start.
  [[nodiscard]] bool down() const noexcept { return disconnected_ || lost_; }
  void set_link(bool up) noexcept;
  // Whether a completed receive transfer is a frame to deliver (or an error to report);
  // false: dropped, submit again. A frame is trimmed to itself.
  bool take(usb::transfer& t) noexcept;

  // --- register access -------------------------------------------------------------------
  // The scratch lease's memory for one request, which the device keeps: a request whose
  // coroutine frame is refused does not take it along.
  vtr::lease register_buffer() noexcept {
    return vtr::lease::borrow({scratch_.storage(), scratch_.capacity()});
  }
  [[gnu::noinline]] task<io::result<std::uint32_t>> read(std::uint16_t r, io::cancel_token stop);
  [[gnu::noinline]] task<io::result<void>> write(std::uint16_t r, std::uint32_t v,
                                                 io::cancel_token stop);
  // Sets `bit` of `r` and polls until the device clears it.
  task<io::result<void>> reset_until_clear(std::uint16_t r, std::uint32_t bit,
                                           io::cancel_token stop);
  task<io::result<void>> mii_wait(io::cancel_token stop);
  static constexpr std::uint32_t mii_command(std::uint8_t index, bool write) noexcept {
    return phy::address << 11 | std::uint32_t{index} << 6 | (write ? bits::mii_write : 0) |
           bits::mii_busy;
  }
  task<io::result<std::uint16_t>> mdio_read(std::uint8_t index, io::cancel_token stop);
  task<io::result<void>> mdio_write(std::uint8_t index, std::uint16_t value, io::cancel_token stop);
  // BMSR (read twice: its link bit latches low), and on a link the duplex into MAC_CR.
  task<io::result<void>> update_link(io::cancel_token stop);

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
  bool phy_pending_ = false;                         // a PHY interrupt not yet handled
  bool disconnected_ = false, out_clearing_ = false; // disconnected_: by lose() or cut()
  bool started_ = false; // start() succeeded once: a restart keeps the address
  bool given_ = false;   // mac_ came from the program: no start reads the chip's
  // Not started yet, or detached: receives and sends fail with not_connected until a start.
  // stop() before the first start clears it: then they are closed.
  bool lost_ = true;
  bool bounced_ = false; // the link went and came back since link_changed() last reported
};

} // namespace vtr::lan95xx

#include <vtr/lan95xx/detail/lan95xx_impl.hpp> // IWYU pragma: export
