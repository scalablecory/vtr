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
// it the receive fails with message_too_long (the next one goes on discarding).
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
// Loss and recovery: a transfer that fails with not_connected marks the function gone().
// detach() tears it down: sends and receives throw io_failure (not_connected) from then
// on, so a receive loop backs off rather than stops; the link goes down, every transfer in
// flight is canceled, and detach() returns once each has completed (the leases back).
// start() may bring up the function again, enumerated anew (recovery.hpp): only one with
// the MAC address and segment size the device had is taken (address_unavailable
// otherwise), and the link comes up. link_changed() reports an outage between two calls
// as a down, then an up. What throws and what is a value: README, Errors.
#pragma once

#include <array>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/buffer/lease.hpp>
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

  // Brings up function `f` of enumerated device `d` (which, like this object, stays where
  // it is while the device runs). `scratch`: at least 256 bytes, for the string
  // descriptors (read_string). Errors: the requests' (host.hpp); io_failure for a MAC
  // string that does not parse; invalid_argument while the device runs, or while
  // transfers of a detached function are still in flight (detach() first). Again after
  // detach(): address_unavailable for a function with another MAC address or segment
  // size than the device had (counted in `refused`; the device stays down).
  task<io::result<void>> start(device& d, const ecm_function& f, vtr::lease scratch,
                               io::cancel_token stop) {
    if (scratch.capacity() < 256 || ready_ || in_flight() != 0)
      co_return std::unexpected(io::error::invalid_argument);
    scratch.clear(); // a control OUT sends the lease's bytes: none here
    auto c = co_await control(*h_, *timers_, d.ep0, set_configuration(f.configuration),
                              std::move(scratch), stop);
    scratch = std::move(c.buffer);
    if (!c.status)
      co_return std::unexpected(c.status.error());
    // The first language of string 0 (9.6.7), then the MAC in it.
    if (auto r = co_await read_string(*h_, *timers_, d, 0, 0, scratch, stop); !r)
      co_return std::unexpected(r.error());
    const auto lang = parse_first_language(scratch.bytes());
    if (!lang)
      co_return std::unexpected(io::error::io_failure);
    if (auto r = co_await read_string(*h_, *timers_, d, f.mac_string, *lang, scratch, stop); !r)
      co_return std::unexpected(r.error());
    const auto mac = parse_mac_string(scratch.bytes());
    if (!mac)
      co_return std::unexpected(io::error::io_failure);
    if (started_ && (*mac != mac_ || f.max_segment != f_.max_segment)) {
      ++stats_.refused; // the stack keeps its address and MTU: not this function's
      co_return std::unexpected(io::error::address_unavailable);
    }
    scratch.clear();
    c = co_await control(*h_, *timers_, d.ep0, set_interface(f.data_interface, f.data_alternate),
                         std::move(scratch), stop);
    scratch = std::move(c.buffer);
    if (!c.status)
      co_return std::unexpected(c.status.error());
    scratch.clear();
    const setup_packet filter{
        request_type::class_ | request_type::to_interface, request_set_ethernet_packet_filter,
        filter_directed | filter_broadcast | filter_all_multicast, f.control_interface, 0};
    c = co_await control(*h_, *timers_, d.ep0, filter, std::move(scratch), stop);
    if (!c.status) {
      if (c.status.error() != io::error::unsupported)
        co_return std::unexpected(c.status.error());
      ++stats_.filter_refused;
    }
    // Nothing of an earlier incarnation is in flight (checked above, and start's own
    // requests are done): the pipes are rebuilt, their toggles at DATA0.
    in_ = endpoint_pipe(d.address, f.bulk_in, d.speed);
    out_ = endpoint_pipe(d.address, f.bulk_out, d.speed);
    if (f.notify)
      notify_ = endpoint_pipe(d.address, *f.notify, d.speed);
    dev_ = &d;
    f_ = f;
    mac_ = *mac;
    discarding_ = false;
    discard_run_ = 0;
    gone_ = false;
    detach_.reset();
    if (started_)
      set_link(true);
    else
      link_up_ = true;
    started_ = true;
    lost_ = false;
    ready_ = true;
    co_return io::result<void>{};
  }

  // Tears the function down (after a loss, gone() or the caller's own check; or before a
  // planned restart): sends and receives fail with not_connected from now on, the link
  // goes down, and every transfer in flight is canceled. Returns once each has completed
  // (its lease is back with its owner), or timed_out if they have not within `limit`
  // (call it again: nothing is reused until they have). Does nothing before start().
  task<io::result<void>> detach(io::cancel_token stop, time::duration limit = detach_limit) {
    if (!started_)
      co_return io::result<void>{};
    if (ready_) {
      ready_ = false;
      lost_ = true;
      ++stats_.detaches;
      set_link(false);
    }
    detach_.request_cancel(); // receives, the notification read, the OUT endpoint's clear
    for (auto& s : tx_) {
      if (s.in_use && !s.cancel.requested()) {
        s.torn = true;
        s.cancel.request_cancel();
      }
    }
    const time::instant give_up = timers_->now() + limit;
    while (in_flight() != 0) {
      if (timers_->now() >= give_up)
        co_return std::unexpected(io::error::timed_out);
      if (auto r = co_await timers_->sleep_until(timers_->now() + detach_poll, stop); !r)
        co_return std::unexpected(r.error());
    }
    co_return io::result<void>{};
  }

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
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept {
    io::packet_capabilities c;
    c.mtu = static_cast<std::uint16_t>(
        f_.max_segment > ethernet_header ? f_.max_segment - ethernet_header : 0);
    return c;
  }
  [[nodiscard]] const ecm_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] std::uint16_t max_segment() const noexcept { return f_.max_segment; }
  // The spare room a receive lease needs: max_segment rounded up to whole packets, plus
  // one packet, so that a full transfer is always longer than any frame.
  [[nodiscard]] std::uint32_t receive_room() const noexcept {
    const std::uint32_t mps = in_.max_packet == 0 ? 1 : in_.max_packet;
    return (f_.max_segment + mps - 1) / mps * mps + mps;
  }
  [[nodiscard]] std::size_t tx_in_flight() const noexcept { return busy_slots_; }

  // Link state as of the last notification (connected until one says otherwise).
  [[nodiscard]] bool link_up() const noexcept { return link_up_; }
  // The new state if it changed since the last call. An outage that went down and back up
  // between two calls is reported as down, then up at the next call.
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

  // Reads notifications until `stop` (returns at once without the endpoint, or before
  // start). While the function is detached it reads nothing and waits for a start; a
  // function started again without the endpoint is taken as connected.
  task<void> run(io::cancel_token stop) {
    if (!ready_ || !f_.notify)
      co_return;
    while (!stop.requested()) {
      if (ready_ && f_.notify) {
        ecm_detail::either_cancel cancel(stop, detach_.token());
        ++notify_ops_;
        auto c = co_await submit(*h_, notify_, notify_buf_.borrow(), cancel.token());
        --notify_ops_;
        if (c.status) {
          const auto n = parse_notification(c.buffer.bytes());
          if (!n)
            ++stats_.notify_errors;
          else if (n->code == notify_network_connection)
            set_link(n->value != 0);
        } else if (c.status.error() == io::error::closed ||
                   (c.status.error() == io::error::canceled && stop.requested())) {
          break;
        } else if (c.status.error() == io::error::canceled) {
          // detached: wait for the next start
        } else if (c.status.error() == io::error::unsupported) { // halted: clear it (9.4.5)
          ++stats_.notify_errors;
          notify_.toggle = false;
          ++notify_ops_;
          auto r = co_await control(*h_, *timers_, dev_->ep0, clear_halt(f_.notify->address),
                                    vtr::lease{}, cancel.token());
          --notify_ops_;
          if (r.status)
            ++stats_.halts;
        } else if (c.status.error() != io::error::timed_out) {
          if (c.status.error() == io::error::not_connected)
            gone_ = true;
          ++stats_.notify_errors;
        }
      }
      // Failures wait the period too: an endpoint that fails at once is not a spin.
      co_await io::pause_until(*timers_, timers_->now() + notify_period, stop);
    }
  }
  time::duration notify_period = time::milliseconds(100);

  // --- packet_device ---------------------------------------------------------------------
  class receive_awaiter {
  public:
    receive_awaiter(ecm_device* d, vtr::lease l, io::cancel_token t) noexcept
        : d_(d), caller_(t), cancel_(t, d->detach_.token()) {
      t_.self = this;
      t_.p = &d->in_;
      t_.buffer = std::move(l);
      t_.token = cancel_.token();
      t_.on_complete = &done;
    }
    receive_awaiter(const receive_awaiter&) = delete;
    receive_awaiter& operator=(const receive_awaiter&) = delete;
    bool await_ready() noexcept {
      if (caller_.requested()) {
        result_ = std::unexpected(io::error::canceled);
        return true;
      }
      if (!d_->ready_ || d_->gone_) { // lost: not_connected, so a receive loop retries
        result_ =
            std::unexpected(d_->lost_ || d_->gone_ ? io::error::not_connected : io::error::closed);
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
      ++d_->rx_ops_;
      d_->h_->submit(t_);
    }
    io::completion<std::size_t> await_resume() { // a second STALL: the device's io_failure
      if (!result_ && result_.error() == io::error::unsupported)
        vtr::raise<vtr::io_failure>(io::error::unsupported);
      return io::packet_received({std::move(result_), std::move(t_.buffer)});
    }

  private:
    struct node : transfer {
      receive_awaiter* self = nullptr;
    };
    static void done(transfer& t) noexcept {
      auto* a = static_cast<node&>(t).self;
      ecm_device& d = *a->d_;
      if (!t.status && t.status.error() == io::error::unsupported && !a->cleared_) {
        // The bulk IN endpoint is halted: DATA0 next, and CLEAR_FEATURE(ENDPOINT_HALT).
        a->cleared_ = true;
        d.in_.toggle = false;
        a->c_.self = a;
        a->c_.p = &d.dev_->ep0;
        a->c_.setup = clear_halt(d.f_.bulk_in.address);
        a->c_.buffer = vtr::lease{};
        a->c_.token = a->t_.token;
        a->c_.on_complete = &cleared;
        d.h_->submit(a->c_);
        return;
      }
      if (d.take(t)) {
        a->finish(std::move(t.status));
      } else {
        t.buffer.clear();
        d.h_->submit(t); // dropped: the next transfer
      }
    }
    static void cleared(transfer& t) noexcept {
      auto* a = static_cast<node&>(t).self;
      ecm_device& d = *a->d_;
      if (!t.status) { // the clear failed: so does the receive
        if (t.status.error() != io::error::canceled)
          ++d.stats_.rx_errors;
        if (t.status.error() == io::error::not_connected)
          d.gone_ = true;
        a->finish(std::move(t.status));
        return;
      }
      ++d.stats_.halts;
      a->t_.buffer.clear();
      d.h_->submit(a->t_);
    }
    // The receive's terminal completion: the lease is back in t_. A cancellation the
    // caller did not ask for is detach()'s: the function is gone, not_connected.
    void finish(io::result<std::size_t> r) noexcept {
      --d_->rx_ops_;
      if (!r && r.error() == io::error::canceled && !caller_.requested())
        r = std::unexpected(io::error::not_connected);
      result_ = std::move(r);
      waiter_.resume();
    }
    ecm_device* d_;
    io::cancel_token caller_;
    ecm_detail::either_cancel cancel_; // the caller's token or detach()
    node t_{};
    node c_{}; // the CLEAR_FEATURE(ENDPOINT_HALT) of a stalled receive
    bool cleared_ = false;
    std::coroutine_handle<> waiter_{};
    io::result<std::size_t> result_{std::size_t{0}};
  };
  receive_awaiter receive(vtr::lease l, io::cancel_token t = {}) noexcept {
    return {this, std::move(l), t};
  }

  // A frame of 1 to max_segment() bytes. Throws: README, Errors.
  io::outcome<void> try_transmit(vtr::lease l) {
    if (!ready_ || gone_)
      io::raise_packet_failure(lost_ || gone_ ? io::error::not_connected : io::error::closed);
    if (l.size() == 0 || l.size() > f_.max_segment)
      io::raise_packet_failure(io::error::invalid_argument);
    const bool zlp = l.size() % out_.max_packet == 0;
    const std::size_t need = zlp ? 2 : 1;
    if (Slots - busy_slots_ < need) {
      ++stats_.tx_full;
      return std::unexpected(io::error::no_buffer_space);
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
  static void sent(transfer& t) noexcept {
    auto& s = static_cast<tx_slot&>(t);
    ecm_device& d = *s.owner;
    s.deadline.reset();
    if (!t.status && t.status.error() == io::error::canceled) {
      // Its deadline (the function did not take it in tx_limit), or detach().
      if (!s.torn)
        ++d.stats_.tx_timeouts;
    } else if (!t.status) {
      ++d.stats_.tx_errors;
      if (t.status.error() == io::error::not_connected)
        d.gone_ = true;
      if (t.status.error() == io::error::unsupported && !d.out_clearing_ && d.ready_) {
        // The bulk OUT endpoint is halted: no packet of this send moved, so DATA0 is next
        // for every send from here on; and CLEAR_FEATURE(ENDPOINT_HALT).
        d.out_clearing_ = true;
        d.out_.toggle = false;
        d.clear_out_.owner = &d;
        d.clear_out_.p = &d.dev_->ep0;
        d.clear_out_.setup = clear_halt(d.f_.bulk_out.address);
        d.clear_out_.buffer = vtr::lease{};
        d.clear_out_.token = d.detach_.token();
        d.clear_out_.on_complete = &out_cleared;
        d.h_->submit(d.clear_out_);
      }
    }
    t.buffer.reset(); // the terminal completion: the lease goes back, the slot is free
    s.in_use = false;
    --d.busy_slots_;
  }
  static void out_cleared(transfer& t) noexcept {
    auto& d = *static_cast<tx_slot&>(t).owner;
    d.out_clearing_ = false;
    if (t.status)
      ++d.stats_.halts;
    else if (t.status.error() == io::error::not_connected)
      d.gone_ = true;
  }
  // Whether a completed receive transfer is a frame to deliver (or an error to report);
  // false: dropped, submit again.
  bool take(transfer& t) noexcept {
    if (!t.status) {
      if (t.status.error() != io::error::canceled)
        ++stats_.rx_errors;
      if (t.status.error() == io::error::not_connected)
        gone_ = true;
      return true;
    }
    const std::size_t n = *t.status;
    if (discarding_) { // inside an over-long frame: up to its short packet
      ++stats_.rx_discarded;
      discarding_ = n == t.requested;
      if (discarding_ && ++discard_run_ >= discard_limit) {
        discard_run_ = 0; // this receive gives up; the next one goes on discarding
        ++stats_.rx_errors;
        t.status = std::unexpected(io::error::message_too_long);
        return true;
      }
      return false;
    }
    if (n == t.requested || n > f_.max_segment) {
      ++stats_.rx_too_long;
      ++stats_.rx_discarded;
      discarding_ = n == t.requested;
      discard_run_ = 1;
      return false;
    }
    if (n == 0) {
      ++stats_.rx_empty;
      return false;
    }
    if (n < ethernet_header) {
      ++stats_.rx_runts;
      return false;
    }
    ++stats_.rx_frames;
    return true;
  }
  void set_link(bool up) noexcept {
    if (up == link_up_)
      return;
    ++stats_.link_changes;
    link_up_ = up;
    if (link_up_ == reported_)
      bounced_ = true; // back where link_changed() last left it: the outage still reported
  }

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
  bool lost_ = false;    // detached: sends and receives fail with not_connected
  bool gone_ = false;    // a transfer failed with not_connected
  bool link_up_ = false, reported_ = true;
  bool bounced_ = false; // the link went and came back since link_changed() last reported
  bool discarding_ = false;
  bool out_clearing_ = false;
};

} // namespace vtr::usb::cdc
