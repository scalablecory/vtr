// Enumeration (USB 2.0 9.1.2, 9.2.6): a device on a port that was just reset answers at
// address 0; the host reads the first eight bytes of its device descriptor for the
// control endpoint's packet size, gives it an address, reads the whole device descriptor
// and its configurations. Then a class driver picks a configuration (cdc_ecm.hpp's
// find_ecm) and sets it.
//
// Every request here has a time limit (`request_limit`, 5 s: 9.2.6.4 gives a standard
// request with a data stage 500 ms per packet and 5 s in all), always armed (decision
// 0093). The delays
// are the specification's: the root port held in reset 50 ms (7.1.7.5 TDRSTR), 10 ms of
// reset recovery (TRSTRCY), 2 ms after SET_ADDRESS (9.2.6.3).
//
// Coroutine frames: each call is a task (one frame each, from the frame allocator the
// composition installs), and control() one more under it; enumeration runs once per
// device, not per packet. enumerate() and read_configuration(), as hub.hpp's, hub_path.hpp's
// and cdc_ecm.hpp's bring-up steps, are `noinline`: a caller that makes one into a variable
// before it awaits it keeps its frame out of its own under Clang, which may put the frame of a
// call that it inlines there. A frame that is refused throws vtr::out_of_space.
//
// One device answers at address 0 at a time, and a request to it names no port. So one device
// is enumerated at a time on a controller, from its port's reset to enumerate()'s end; and when
// that ends early in any way (an error, a cancel, a refused frame), the device may be left at
// address 0, or at its new one. enumerate() does not know the port, and after a cancel or a
// refused frame could not turn it off, so whoever resets the next port sees to it: a
// controller's next root port reset does (one root port resets every device below it;
// xhci::host disables the port that was left), and hub_device::enumerate_port for its hub's
// ports. After hub_device::reset_port the caller does it, with disable_port. Several hubs, or a
// hub and root ports, on one controller do not know of each other: shared_bus.hpp is for those.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/host.hpp>

namespace vtr::usb {

inline constexpr time::duration request_limit = time::seconds(5);
inline constexpr time::duration root_reset_time = time::milliseconds(50);
inline constexpr time::duration reset_recovery = time::milliseconds(10);
inline constexpr time::duration set_address_recovery = time::milliseconds(2);
// How long a reset port may take to report itself enabled, in 1 ms steps.
inline constexpr int port_enable_polls = 20;
// The connect a root port waits for (a device connects some time after the port is
// powered: tens to hundreds of milliseconds on a Pi), looked for every connect_poll; and
// the debounce after it (7.1.7.3 TATTDB) before the reset.
inline constexpr time::duration root_connect_limit = time::seconds(2);
inline constexpr time::duration connect_poll = time::milliseconds(10);
inline constexpr time::duration attach_debounce = time::milliseconds(100);

// One control request with request_limit. At the limit the transfer is stopped, and its status
// is timed_out; it is canceled only when `stop` was requested.
template <host_controller H, io::timer_service T>
task<io::completion<std::size_t>> control(H& h, T& timers, pipe& p, setup_packet s, vtr::lease l,
                                          io::cancel_token stop,
                                          time::duration limit = request_limit) {
  io::linked_cancel_source src(stop);
  typename T::deadline dl(timers, src.source(), timers.now() + limit);
  auto c = co_await submit(h, p, s, std::move(l), src.token());
  if (!c.status && c.status.error() == io::error::canceled && !stop.requested())
    c.status = std::unexpected(io::error::timed_out);
  co_return c;
}

// A controller that several enumerations share (shared_bus.hpp): enumerate() tells it when a
// device has its address.
template <class H>
concept shares_bus = requires(H& h, std::uint8_t address) { h.given(address); };

// Waits for a device on the root port (up to `connect_limit`, then the 100 ms debounce,
// which it must stay connected through), resets the port and returns the device's speed:
// not_connected if none connected in time; io_failure if the port does not report itself
// enabled within port_enable_polls ms of the reset ending. A port with a `before_reset(timers,
// stop)` (enumerate_root's) has it awaited right before the reset, and its error returned.
template <class H, io::timer_service T>
  requires root_hub<H>
task<io::result<speed>> reset_root_port(H& h, T& timers, io::cancel_token stop,
                                        time::duration connect_limit = root_connect_limit) {
  const time::instant give_up = timers.now() + connect_limit;
  for (;;) {
    if (h.port().connected) {
      if (auto r = co_await timers.sleep_until(timers.now() + attach_debounce, stop); !r)
        co_return std::unexpected(r.error());
      if (h.port().connected)
        break;
    }
    if (timers.now() >= give_up)
      co_return std::unexpected(io::error::not_connected);
    if (auto r = co_await timers.sleep_until(timers.now() + connect_poll, stop); !r)
      co_return std::unexpected(r.error());
  }
  if constexpr (requires { h.before_reset(timers, stop); })
    if (auto r = co_await h.before_reset(timers, stop); !r)
      co_return std::unexpected(r.error());
  h.set_port_reset(true);
  const auto held = co_await timers.sleep_until(timers.now() + root_reset_time, stop);
  h.set_port_reset(false);
  if (!held)
    co_return std::unexpected(held.error());
  bool enabled = false;
  for (int i = 0; i < port_enable_polls && !enabled; ++i) {
    if (auto r = co_await timers.sleep_until(timers.now() + time::milliseconds(1), stop); !r)
      co_return std::unexpected(r.error());
    enabled = h.port().enabled;
  }
  if (!enabled)
    co_return std::unexpected(h.port().connected ? io::error::io_failure
                                                 : io::error::not_connected);
  if (auto r = co_await timers.sleep_until(timers.now() + reset_recovery, stop); !r)
    co_return std::unexpected(r.error());
  co_return h.port().speed;
}

// What enumeration learned: the device's address and speed, its control pipe and its
// device descriptor.
struct device {
  std::uint8_t address = 0;
  usb::speed speed = usb::speed::full;
  device_descriptor descriptor{};
  pipe ep0{};
};

// The smallest scratch lease `enumerate` takes.
inline constexpr std::uint32_t scratch_bytes = 64;

// Enumerates the device that answers at address 0 after its port was reset, giving it
// `address` (1 to 127). `scratch`: a lease of at least `scratch_bytes` (the device
// descriptor in whole 64-byte packets), returned to the caller (its contents undefined).
// `d` must stay where it is while the task runs (its ep0 is the pipe in use) and is
// filled on success. Errors: invalid_argument (an address out of range, a scratch lease
// too small), the transfer errors of host.hpp, and io_failure for a descriptor that does
// not parse.
template <host_controller H, io::timer_service T>
[[gnu::noinline]] task<io::result<void>> enumerate(H& h, T& timers, usb::speed spd,
                                                   std::uint8_t address, vtr::lease& scratch,
                                                   device& d, io::cancel_token stop) {
  if (address == 0 || address > max_address || scratch.capacity() < scratch_bytes)
    co_return std::unexpected(io::error::invalid_argument);
  // Eight bytes at address 0 with an 8-byte control endpoint: every device's first
  // packet holds them (9.6.1), whatever its bMaxPacketSize0.
  d = device{};
  d.speed = spd;
  d.ep0 = control_pipe(0, 8, spd);
  scratch.clear();
  auto c = co_await control(h, timers, d.ep0, get_descriptor(descriptor::device, 0, 8),
                            std::move(scratch), stop);
  scratch = std::move(c.buffer);
  if (!c.status)
    co_return std::unexpected(c.status.error());
  const auto mps0 = parse_max_packet0(scratch.bytes());
  if (!mps0)
    co_return std::unexpected(io::error::io_failure);
  d.ep0.max_packet = *mps0;

  scratch.clear();
  c = co_await control(h, timers, d.ep0, set_address(address), std::move(scratch), stop);
  scratch = std::move(c.buffer);
  if (!c.status)
    co_return std::unexpected(c.status.error());
  if (auto r = co_await timers.sleep_until(timers.now() + set_address_recovery, stop); !r)
    co_return std::unexpected(r.error());
  d.ep0.address = address;
  d.address = address;
  if constexpr (shares_bus<H>)
    h.given(address);

  scratch.clear();
  c = co_await control(h, timers, d.ep0,
                       get_descriptor(descriptor::device, 0, device_descriptor_size),
                       std::move(scratch), stop);
  scratch = std::move(c.buffer);
  if (!c.status)
    co_return std::unexpected(c.status.error());
  const auto desc = parse_device_descriptor(scratch.bytes());
  if (!desc || desc->max_packet0 != d.ep0.max_packet)
    co_return std::unexpected(io::error::io_failure);
  d.descriptor = *desc;
  co_return io::result<void>{};
}

// Reads configuration `index` (0 to bNumConfigurations - 1) into `buf` (its active region
// becomes the whole configuration, header first) and returns its header. message_too_long
// if the configuration, in whole control packets, is larger than `buf`'s capacity;
// io_failure if the header does not parse or the device returned fewer bytes than it said.
template <host_controller H, io::timer_service T>
[[gnu::noinline]] task<io::result<configuration_header>>
read_configuration(H& h, T& timers, device& d, std::uint8_t index, vtr::lease& buf,
                   io::cancel_token stop) {
  if (buf.capacity() < control_in_room(d.ep0, configuration_header_size))
    co_return std::unexpected(io::error::invalid_argument);
  buf.clear();
  auto c = co_await control(
      h, timers, d.ep0, get_descriptor(descriptor::configuration, index, configuration_header_size),
      std::move(buf), stop);
  buf = std::move(c.buffer);
  if (!c.status)
    co_return std::unexpected(c.status.error());
  const auto head = parse_configuration_header(buf.bytes());
  if (!head)
    co_return std::unexpected(io::error::io_failure);
  if (control_in_room(d.ep0, head->total_length) > buf.capacity())
    co_return std::unexpected(io::error::message_too_long);
  buf.clear();
  c = co_await control(h, timers, d.ep0,
                       get_descriptor(descriptor::configuration, index, head->total_length),
                       std::move(buf), stop);
  buf = std::move(c.buffer);
  if (!c.status)
    co_return std::unexpected(c.status.error());
  const auto again = parse_configuration_header(buf.bytes());
  if (*c.status != head->total_length || !again || again->total_length != head->total_length)
    co_return std::unexpected(io::error::io_failure);
  co_return *again;
}

// Reads string descriptor `index` in `language` into `buf` (its active region: the whole
// descriptor; it asks for 255 bytes, so `buf` needs control_in_room(ep0, 255): 256 bytes
// for any control packet size). io_failure if what came back is not a string descriptor.
template <host_controller H, io::timer_service T>
task<io::result<void>> read_string(H& h, T& timers, device& d, std::uint8_t index,
                                   std::uint16_t language, vtr::lease& buf, io::cancel_token stop) {
  constexpr std::uint16_t room = 255;
  if (buf.capacity() < control_in_room(d.ep0, room))
    co_return std::unexpected(io::error::invalid_argument);
  buf.clear();
  auto c =
      co_await control(h, timers, d.ep0, get_descriptor(descriptor::string, index, room, language),
                       std::move(buf), stop);
  buf = std::move(c.buffer);
  if (!c.status)
    co_return std::unexpected(c.status.error());
  if (!string_units(buf.bytes()))
    co_return std::unexpected(io::error::io_failure);
  co_return io::result<void>{};
}

} // namespace vtr::usb
