// The USB host side every class driver is written against (decision 0070): pipes, transfer
// requests and the host-controller concept a controller driver (hal/dwc2, hal/xhci, the
// simulated controller in testing/) implements.
//
// A pipe is one endpoint of one device as the host addresses it: device address, endpoint
// number and direction, type, maximum packet size, speed, and the data toggle of the next
// packet. The class driver owns its pipes (they outlive every transfer on them); the
// controller marks the pipe busy while a transfer runs. DWC2 updates `toggle` as packets
// go; xHCI keeps the data toggles itself and does not use `toggle`.
//
// A transfer is one request on one pipe, owned by its submitter until it completes:
//  - control pipes: the SETUP stage `setup`, then a data stage of at most `setup.length`
//    bytes (IN: read into the lease's spare room, which must hold them rounded up to
//    whole packets, since a controller may let the device write that much; what it sends
//    past `setup.length` is neither committed nor counted; OUT: the lease's active
//    region, which must be that long), then the status stage;
//  - bulk and interrupt pipes: IN reads up to the lease's spare room, rounded down to a
//    whole number of maximum-size packets (at least one) and capped at what the
//    controller can ask for at once (DWC2: 1023 packets; xHCI: 1 MiB), and ends at a short packet
//    or when that many bytes came; OUT sends the active region (empty: a zero-length packet), as
//    packets of the pipe's maximum size.
// `status` is the bytes moved (the data stage's, for control) or the error:
//  - unsupported: the endpoint answered STALL (a request it does not support, a halted
//    endpoint: the class driver clears the halt with usb::clear_halt and sets the pipe's
//    toggle back to DATA0, 9.4.5; DWC2 does neither; xHCI, which keeps the toggle,
//    sees that CLEAR_FEATURE succeed and resets the endpoint to DATA0 before its next use);
//  - timed_out: an interrupt endpoint answered NAK (nothing to report this interval).
//    DWC2 only: xHCI does not report NAKs, so its interrupt IN stays pending until data
//    comes or the reader cancels it;
//  - message_too_long: the device sent more than was asked (babble);
//  - io_failure: a transaction error the controller gave up on (CRC, timeout, bus error);
//  - not_connected: no device, or the port is disabled;
//  - invalid_argument: a request the controller cannot express (sizes, a pipe it cannot
//    reach);
//  - no_buffer_space: the DMA domain refused the buffer;
//  - canceled: `token` was canceled; closed: the controller shut down.
// The lease comes back in `buffer` with every completion: on success its active region
// grew by the bytes read (IN). One exception: a controller that cannot be shown to have
// stopped may still write to it, so the transfer completes as `closed` with `buffer`
// empty, and the controller's driver keeps the lease until it has stopped, for good if
// the driver is destroyed first (hal/xhci's "Quarantine"). A class driver that lends its
// own members (cdc::ecm_device, hid::keyboard) must therefore outlive that: with such a
// controller it has static storage.
//
// A read of an interrupt endpoint that fails (io_failure, message_too_long, canceled) may have lost
// a packet, or none: the device had nothing to send, or sends it again. With the pipe's `in_doubt`
// set nobody knows yet, and the data PID of the next packet tells. If one read was in doubt since
// the last packet that came, then
//  - a read that succeeds says that nothing was lost;
//  - one that ends with io_failure and `in_doubt` no longer set says that a packet was, and the one
//    after it too, which the controller threw away for its PID.
// After two doubts with no packet between them a success says nothing: two that were lost leave the
// same PID as none. A pipe that begins, or whose endpoint was halted, is one doubt by itself: the
// device may not have gone back to DATA0. A read that answers "nothing to report" settles nothing.
// A packet that the device sends once more, since it did not hear that it was taken, is no loss:
// its read ends with timed_out, and sets `in_doubt`. So a reader that takes each io_failure for a
// loss is right for a device that keeps to its toggle, and one that wants to know counts the doubts
// (hid::keyboard).
//
// submit(t) never completes inline: the controller calls `t.on_complete(t)` from its
// poll(), after which it no longer touches `t` (the callback may submit it again). At
// most one transfer per pipe runs at once (the data toggle needs the order); others on a
// busy pipe, and any when every channel is busy, wait in submission order. Cancellation
// is a request: the controller stops the transfer (halting its channel) and completes it
// with canceled once the hardware let go of the buffer.
//
// A transfer that fails keeps its pipe until its on_complete has run: a class driver can
// cancel what waits behind it, or set the toggle back, before the next one starts. Whether
// the device took a part of an OUT transfer that failed is in `untouched`: true only when
// the controller knows that no packet of it reached the device, so false (it may have) is
// also the answer of a controller that cannot tell.
#pragma once

#include <concepts>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/error.hpp>
#include <vtr/usb/usb.hpp>

namespace vtr::usb {

struct pipe {
  std::uint8_t address = 0;  // device address, 0 until SET_ADDRESS
  std::uint8_t endpoint = 0; // endpoint number, 0 to 15
  usb::direction dir = direction::out;
  transfer_type type = transfer_type::control;
  std::uint16_t max_packet = 8;
  std::uint8_t interval = 0; // bInterval (interrupt endpoints)
  usb::speed speed = usb::speed::full;
  bool toggle = false; // DATA1 next (bulk and interrupt); the controller keeps it
  bool busy = false;   // a transfer on it is running (the controller's)
  // Interrupt IN, and the controller's too: the device may have sent a packet that nobody has, or
  // sends one again (the header comment). DWC2 only.
  bool in_doubt = false;
  // The last packet surely came, since the pipe began or its endpoint was halted (the same).
  bool settled = false;
};

constexpr pipe control_pipe(std::uint8_t address, std::uint16_t max_packet0,
                            usb::speed s) noexcept {
  return pipe{address, 0, direction::out, transfer_type::control, max_packet0, 0, s, false, false};
}
constexpr pipe endpoint_pipe(std::uint8_t address, const endpoint_descriptor& e,
                             usb::speed s) noexcept {
  return pipe{address, e.number(), e.dir(), e.type, e.max_packet, e.interval, s, false, false};
}

struct transfer : list_hook {
  using complete_fn = void (*)(transfer&) noexcept;
  pipe* p = nullptr;
  setup_packet setup{}; // control pipes only
  vtr::lease buffer;
  io::cancel_token token;
  complete_fn on_complete = nullptr;
  io::result<std::size_t> status{std::size_t{0}};

  // The controller's while the transfer is submitted.
  struct cancel_hook : io::cancel_registration {
    transfer* self = nullptr;
  } cancel_reg;
  bool cancel_requested = false;
  std::uint8_t stage = 0;
  bool holds_pipe = false; // transfer_queue's: next() gave it the pipe
  // Bulk and interrupt OUT, valid with a `status` that is an error (the header comment).
  bool untouched = false;
  std::uint32_t requested = 0;
};

// The bytes an IN transfer on `p` asks for, given `room` bytes of spare space: whole
// maximum-size packets only (a device may send a full packet whatever is left), 0 if not
// even one fits.
constexpr std::uint32_t in_request_size(const pipe& p, std::uint32_t room) noexcept {
  return p.max_packet == 0 ? 0 : room - room % p.max_packet;
}
// The spare room a control IN data stage of `length` bytes needs on `p`: whole packets.
constexpr std::uint32_t control_in_room(const pipe& p, std::uint16_t length) noexcept {
  return p.max_packet == 0
             ? length
             : (std::uint32_t{length} + p.max_packet - 1) / p.max_packet * p.max_packet;
}

// A host controller: takes transfers (above) and completes them from poll().
template <class H>
concept host_controller = requires(H& h, transfer& t) {
  h.submit(t);
  { h.poll() } -> std::same_as<bool>;
};

// The root port of a controller: its state, and reset and power driven by the caller,
// which owns the timing (reset_root_port in enumerate.hpp holds reset for 50 ms).
struct port_status {
  bool connected = false;
  bool enabled = false;
  bool overcurrent = false;
  usb::speed speed = usb::speed::full;
};
template <class H>
concept root_hub = requires(H& h, bool on) {
  { h.port() } -> std::same_as<port_status>;
  h.set_port_reset(on);
};

// The coroutine that waits for a transfer, as a member of the awaiter that holds the
// transfer. Destroyed while it waits, it panics: the controller has the transfer's address,
// and the device may still write to its buffer, so neither can go before the completion.
class transfer_waiter {
public:
  transfer_waiter() = default;
  transfer_waiter(const transfer_waiter&) = delete;
  transfer_waiter& operator=(const transfer_waiter&) = delete;
  ~transfer_waiter() {
    if (h_) [[unlikely]]
      abandoned();
  }
  // Before the transfer is submitted.
  void set(std::coroutine_handle<> waiting) noexcept { h_ = waiting; }
  // The transfer has completed. The coroutine may destroy this object.
  void resume() noexcept { std::exchange(h_, {}).resume(); }

private:
  [[noreturn, gnu::cold, gnu::noinline]] static void abandoned() noexcept {
    vtr::panic("usb: a coroutine was destroyed while its transfer ran (cancel it, then await it)");
  }
  std::coroutine_handle<> h_{};
};

// Awaits one transfer: co_await usb::submit(hc, pipe, setup, lease, token) (control), or
// without the setup packet (bulk, interrupt). The coroutine must not be destroyed until the
// transfer has completed: it panics (transfer_waiter).
template <host_controller H>
class transfer_awaiter {
public:
  transfer_awaiter(H& h, pipe& p, const setup_packet& s, vtr::lease l, io::cancel_token t) noexcept
      : h_(&h) {
    t_.p = &p;
    t_.setup = s;
    t_.buffer = std::move(l);
    t_.token = t;
    t_.on_complete = &done;
  }
  transfer_awaiter(const transfer_awaiter&) = delete;
  transfer_awaiter& operator=(const transfer_awaiter&) = delete;
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) noexcept {
    t_.waiter.set(h);
    h_->submit(t_);
  }
  io::completion<std::size_t> await_resume() noexcept {
    return {std::move(t_.status), std::move(t_.buffer)};
  }

private:
  struct node : transfer {
    transfer_waiter waiter;
  };
  static void done(transfer& t) noexcept { static_cast<node&>(t).waiter.resume(); }
  node t_{};
  H* h_;
};

template <host_controller H>
transfer_awaiter<H> submit(H& h, pipe& p, const setup_packet& s, vtr::lease l,
                           io::cancel_token t = {}) noexcept {
  return {h, p, s, std::move(l), t};
}
template <host_controller H>
transfer_awaiter<H> submit(H& h, pipe& p, vtr::lease l, io::cancel_token t = {}) noexcept {
  return {h, p, setup_packet{}, std::move(l), t};
}

} // namespace vtr::usb
