// CDC Ethernet Control Model (USB CDC 1.2 and its ECM subclass 1.2) as an
// io::packet_device: Ethernet frames over a pair of bulk endpoints, over any
// host_controller.
//
// find_ecm() reads a configuration for the function: a Communications interface of the
// Ethernet subclass with its Union and Ethernet Networking functional descriptors (and an
// interrupt endpoint for notifications, optional), and the alternate setting of the Data
// interface the Union names that has one bulk IN and one bulk OUT endpoint. start() sets
// the configuration, reads the MAC address from the iMACAddress string, selects that
// alternate setting (which starts the data path, ECM 3.3) and sets the packet filter to
// directed, broadcast and all multicast (ECM 6.2.4; a device that refuses it is counted and
// used as it is).
//
// Receive: each receive() is a bulk IN transfer into the caller's lease, asking for whole
// packets up to its spare room (which must hold max_segment() rounded up to a packet).
// One frame ends with a short packet (or a zero-length one after a frame that is a
// multiple of the packet size, ECM 3.3.1), so a transfer is one frame. What the device
// sends is untrusted: a transfer that fills the request (more than max_segment bytes: no
// frame is that long) is dropped with everything up to the next short packet (the frame
// counted in rx_too_long, each transfer dropped for it in rx_discarded); one shorter than
// an Ethernet header (14 bytes), and an empty one, is dropped and counted. The transfer is
// then submitted again; the receive completes with the next frame. A device that never
// ends an over-long frame does not hold the receive: after `discard_limit` transfers of
// it the receive fails with message_too_long (the next one goes on discarding). A receive
// that is canceled or fails inside a frame loses that frame: its rest is dropped, too.
//
// Halted endpoints (USB 2.0 9.4.5): a bulk endpoint that answers STALL stays halted until
// the host sends CLEAR_FEATURE(ENDPOINT_HALT), after which it starts again at DATA0. A
// receive whose bulk IN stalls resets the pipe's toggle, clears the halt and receives
// again, once per receive (a second STALL fails it with unsupported); a send that stalls
// fails (tx_errors), and the first stalled send clears the OUT endpoint's halt the same
// way, the sends queued behind it failing until that is done. The notification endpoint
// is cleared by run() alike. Each clear is counted in `halts`. The clear has no time limit
// of its own (a receive waits for its data without one either); the receive's token
// cancels it.
//
// Transmit: try_transmit queues the frame as a bulk OUT transfer (and a zero-length one
// when its length is a multiple of the packet size) on one of `tx_slots` slots; with none
// free it is no_buffer_space (counted). A slot releases the lease when the controller
// completes it. Each send has a deadline, `tx_limit` from try_transmit, so a function that
// NAKs its bulk OUT forever does not keep the slots: the transfer is canceled, and the
// slot is free once it completes (timed out, counted in tx_timeouts).
//
// Notifications (run()): the interrupt endpoint is read every `notify_period` into a
// buffer of whole cache lines (`dma_line`), so a non-coherent domain's maintenance of it
// touches no field the CPU writes meanwhile; NETWORK_CONNECTION sets the link state (ECM
// 6.3.1), reported through link_changed(). A function without the endpoint is taken as
// always connected.
//
// Loss and recovery: a transfer that fails with not_connected marks the function gone(). detach()
// tears it down: sends and receives throw io_failure (not_connected) from then on, as before the
// first start, so a receive loop backs off rather than stops; the link goes down, every transfer in
// flight is canceled, and detach() returns once each has completed (the leases back). start() may
// bring up the function again, enumerated anew (recovery.hpp): only one with the MAC address and
// segment size the device had is taken (address_unavailable otherwise), and the link comes up.
// link_changed() reports an outage between two calls as a down, then an up. What throws and what is
// a value: README, Errors.
//
// The member functions' bodies are in detail/cdc_ecm_impl.hpp, included at the end.
#pragma once

#include <array>
#include <coroutine>
#include <cstddef>
#include <cstdint>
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
#include <vtr/usb/cdc_descriptors.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/host.hpp>
#include <vtr/usb/usb.hpp>

namespace vtr::usb::cdc {

// The cache line a DMA buffer the driver owns is aligned to and fills (the Cortex-A53's
// and A72's 64 bytes): the notification buffer.
inline constexpr std::size_t dma_line = 64;
// Transfers of one over-long frame a receive drops before it fails with message_too_long.
inline constexpr unsigned discard_limit = 64;
// How long a send may wait for the function to take it (ecm_device::tx_limit's default).
inline constexpr time::duration transmit_limit = time::seconds(2);
// How long detach() waits for the transfers in flight to complete, looking every
// detach_poll.
inline constexpr time::duration detach_limit = time::seconds(1);
inline constexpr time::duration detach_poll = time::milliseconds(1);

namespace ecm_detail {
// A cancel source requested when either of two tokens is (an operation's caller, and
// the device's teardown). It stays where it is (the hooks point into it).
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
} // namespace ecm_detail

struct ecm_stats {
  std::uint64_t rx_frames = 0, tx_frames = 0;
  std::uint64_t tx_full = 0;     // sends refused: every slot in flight
  std::uint64_t tx_errors = 0;   // OUT transfers that failed
  std::uint64_t tx_timeouts = 0; // OUT transfers canceled at their deadline (tx_limit)
  std::uint64_t tx_zero_length = 0;
  std::uint64_t rx_errors = 0;    // IN transfers that failed (then the receive fails)
  std::uint64_t rx_runts = 0;     // transfers of 1 to 13 bytes, dropped
  std::uint64_t rx_empty = 0;     // zero-length transfers, dropped
  std::uint64_t rx_too_long = 0;  // frames longer than max_segment, dropped
  std::uint64_t rx_discarded = 0; // transfers dropped as part of those frames
  std::uint64_t halts = 0;        // halted endpoints cleared (CLEAR_FEATURE(ENDPOINT_HALT))
  std::uint64_t link_changes = 0;
  std::uint64_t notify_errors = 0;  // notification reads that failed, or did not parse
  std::uint64_t filter_refused = 0; // SET_ETHERNET_PACKET_FILTER stalled
  std::uint64_t detaches = 0;       // teardowns (detach) of a running function
  std::uint64_t refused = 0;        // restarts refused: another MAC address or segment size
  std::uint64_t no_memory = 0;      // run() was refused a coroutine frame (tried again later)
};

template <host_controller H, io::timer_service T, std::size_t Slots = 16>
class ecm_device {
  static_assert(Slots >= 2, "a frame and its zero-length packet take two slots");

public:
  static constexpr std::size_t tx_slots = Slots;

  ecm_device(H& h, T& timers) noexcept : h_(&h), timers_(&timers) {
    for (auto& s : tx_)
      s.owner = this;
  }
  ecm_device(const ecm_device&) = delete;
  ecm_device& operator=(const ecm_device&) = delete;
  // Not before every receive, send and run() has ended: detach() ends them, stop the rest.
  ~ecm_device() {
    if (in_flight() != 0) [[unlikely]]
      vtr::panic("usb: an ECM device was destroyed while a transfer ran (await detach() first)");
  }

  // Brings up function `f` of enumerated device `d` (which, like this object, stays where
  // it is while the device runs). `scratch`: at least 256 bytes, for the string
  // descriptors (read_string). Errors: the requests' (host.hpp); io_failure for a MAC
  // string that does not parse; invalid_argument while the device runs, or while
  // transfers of a detached function are still in flight (detach() first). Again after
  // detach(): address_unavailable for a function with another MAC address or segment
  // size than the device had (counted in `refused`; the device stays down).
  [[gnu::noinline]] task<io::result<void>> start(device& d, const ecm_function& f,
                                                 vtr::lease scratch, io::cancel_token stop);

  // Tears the function down (after a loss, gone() or the caller's own check; or before a
  // planned restart): sends and receives fail with not_connected from now on, the link
  // goes down, and every transfer in flight is canceled. Returns once each has completed
  // (its lease is back with its owner), or timed_out if they have not within `limit`
  // (call it again: nothing is reused until they have). Does nothing before start().
  task<io::result<void>> detach(io::cancel_token stop, time::duration limit = detach_limit);

  [[nodiscard]] bool ready() const noexcept { return ready_; }
  // A transfer of the running function failed with not_connected: the device (or the
  // port in front of it) went away, and sends and receives fail as after detach(). Cleared
  // by start().
  [[nodiscard]] bool gone() const noexcept { return gone_; }
  // Transfers of this device the controller has not completed yet (sends, receives, the
  // notification read, halt clears).
  [[nodiscard]] std::size_t in_flight() const noexcept {
    return busy_slots_ + rx_ops_ + notify_ops_ + (out_clearing_ ? 1 : 0);
  }
  [[nodiscard]] io::mac_address mac() const noexcept { return mac_; }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept;
  [[nodiscard]] const ecm_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] std::uint16_t max_segment() const noexcept { return f_.max_segment; }
  // The spare room a receive lease needs: max_segment rounded up to whole packets, plus
  // one packet, so that a full transfer is always longer than any frame.
  [[nodiscard]] std::uint32_t receive_room() const noexcept {
    const std::uint32_t mps = in_.max_packet == 0 ? 1 : in_.max_packet;
    return (f_.max_segment + mps - 1) / mps * mps + mps;
  }
  [[nodiscard]] std::size_t tx_in_flight() const noexcept { return busy_slots_; }
  // io::bounded_packet_device, for frames of one transfer each. One whose length is a multiple of
  // the endpoint's packets takes two, and can be refused.
  [[nodiscard]] bool has_room(std::size_t frames) const noexcept {
    return !ready_ || gone_ || busy_slots_ + frames <= Slots;
  }

  // Link state as of the last notification (connected until one says otherwise).
  [[nodiscard]] bool link_up() const noexcept { return link_up_; }
  // The new state if it changed since the last call. An outage that went down and back up
  // between two calls is reported as down, then up at the next call.
  std::optional<bool> link_changed() noexcept;

  // Reads notifications until `stop` (returns at once for a started function without the
  // endpoint). Before the first start, and while the function is detached, it reads nothing
  // and waits for a start; a function that starts meanwhile without the endpoint is taken as
  // connected. A halt's clear whose coroutine frame is refused is counted (`no_memory`) and
  // made after the next read.
  task<void> run(io::cancel_token stop);
  time::duration notify_period = time::milliseconds(100);

  // --- packet_device ---------------------------------------------------------------------
  class receive_awaiter {
  public:
    receive_awaiter(ecm_device* d, vtr::lease l, io::cancel_token t) noexcept;
    receive_awaiter(const receive_awaiter&) = delete;
    receive_awaiter& operator=(const receive_awaiter&) = delete;
    bool await_ready() noexcept;
    void await_suspend(std::coroutine_handle<> h) noexcept;
    io::completion<std::size_t> await_resume(); // a second STALL: the device's io_failure

  private:
    struct node : transfer {
      receive_awaiter* self = nullptr;
    };
    static void done(transfer& t) noexcept;
    static void cleared(transfer& t) noexcept;
    // The receive's terminal completion: the lease is back in t_. A cancellation the
    // caller did not ask for is detach()'s: the function is gone, not_connected.
    void finish(io::result<std::size_t> r) noexcept;
    ecm_device* d_;
    io::cancel_token caller_;
    ecm_detail::either_cancel cancel_; // the caller's token or detach()
    node t_{};
    node c_{}; // the CLEAR_FEATURE(ENDPOINT_HALT) of a stalled receive
    bool cleared_ = false;
    transfer_waiter waiter_; // panics when the coroutine is destroyed before finish()
    io::result<std::size_t> result_{std::size_t{0}};
  };
  receive_awaiter receive(vtr::lease l, io::cancel_token t = {}) noexcept {
    return {this, std::move(l), t};
  }

  // A frame of 1 to max_segment() bytes. Throws: README, Errors.
  io::outcome<void> try_transmit(vtr::lease l);
  // How long a send may wait for the function (from try_transmit to its completion).
  time::duration tx_limit = transmit_limit;

private:
  struct tx_slot : transfer {
    ecm_device* owner = nullptr;
    bool in_use = false;
    bool torn = false; // canceled by detach(), not by its deadline
    io::cancel_source cancel;
    std::optional<typename T::deadline> deadline; // armed while in use (sends only)
    alignas(8) std::byte zero[8]{};
  };
  // A free slot (the caller checked there is one), taken, with its deadline armed.
  tx_slot& reserve() noexcept;
  void launch(tx_slot& s, vtr::lease l) noexcept;
  static void sent(transfer& t) noexcept;
  static void out_cleared(transfer& t) noexcept;
  // Whether a completed receive transfer is a frame to deliver (or an error to report);
  // false: dropped, submit again.
  bool take(transfer& t) noexcept;
  void set_link(bool up) noexcept;

  H* h_;
  T* timers_;
  device* dev_ = nullptr;
  ecm_function f_{};
  pipe in_{}, out_{}, notify_{};
  std::array<tx_slot, Slots> tx_{};
  tx_slot clear_out_{}; // the CLEAR_FEATURE(ENDPOINT_HALT) of a stalled send
  std::size_t busy_slots_ = 0;
  // A DMA target (the interrupt IN): whole cache lines of its own, so a non-coherent
  // domain's clean-and-invalidate never meets a line the CPU dirtied meanwhile.
  static_storage<dma_line, dma_line> notify_buf_{};
  io::mac_address mac_{};
  ecm_stats stats_{};
  unsigned discard_run_ = 0; // transfers of the current over-long frame
  // Canceled by detach(): receives, the notification read, the OUT endpoint's clear.
  io::cancel_source detach_;
  std::size_t rx_ops_ = 0, notify_ops_ = 0; // receives and notification reads in flight
  bool ready_ = false;
  bool started_ = false; // start() succeeded once: a restart keeps the MAC and segment size
  bool gone_ = false;    // a transfer failed with not_connected
  bool link_up_ = false, reported_ = true;
  bool bounced_ = false; // the link went and came back since link_changed() last reported
  bool discarding_ = false;
  bool out_clearing_ = false;
};

} // namespace vtr::usb::cdc

#include <vtr/usb/detail/cdc_ecm_impl.hpp> // IWYU pragma: export
