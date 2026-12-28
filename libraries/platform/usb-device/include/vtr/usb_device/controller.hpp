// For those who write the driver of a USB controller that is the device's end of a cable: what
// device.hpp needs of it (decision 0280). It speaks of whole packets of up to 64 bytes, at full
// speed, and knows nothing of what is in them.
//
// An endpoint is named by its address, as in a descriptor: its number, and bit 7 for one that
// sends to the host. 0x80 and 0x00 are the two directions of the control endpoint.
//
//   connect(on)            the pull-up. A host sees the device from then on, or sees it leave
//   set_address(n)         is called before the status packet of SET_ADDRESS is sent, and holds
//   from
//                          the end of that packet on (USB 2.0, 9.2.6.3: within 2 ms)
//   open(endpoint, type)   it is there and answers NAK. Its next packet is DATA0
//   close()                every endpoint but the control endpoint is gone, with what was in it,
//   and
//                          no frames are watched
//   send(endpoint, bytes)  the packet for the next IN token; the bytes are copied. One at a time:
//                          the next one after `sent`, or after revoke()
//   receive(endpoint)      the next OUT packet is taken; until then the host is told to wait
//   read(endpoint, out)    the bytes of the packet that `received` told of, until receive()
//   stall(endpoint), unstall(endpoint)   the second begins with DATA0 again (9.4.5), and what was
//                          to be sent or received there goes on
//   revoke(endpoint)       takes back a packet that no host has. False: it had gone, and `sent`
//                          comes
//   watch_frames(on)       next_event() gives `frame` each millisecond, and that ends the
//                          processor's sleep. Nothing comes while the host sleeps or is not there
//   next_event()           what happened, one at a time, `none` at the end
//
// The driver keeps the data toggles. On the control endpoint a setup packet sets both directions
// to DATA1, ends whatever ran there and clears its stall. Events of the request before it come
// before it, or never. `doubtful` says that the host may have taken a packet of the request before
// for the answer to this one; the device refuses such a request, and the host asks again.
//
// A bus reset sets the address to 0, does what close() does and clears the control endpoint; the
// event comes after that is done, and nothing from before it comes later.
//
// No call waits longer than a bound of some milliseconds, and none may be made from an interrupt
// handler.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/usb/usb.hpp>

namespace vtr::usb_device {

// The longest packet, and that of the control endpoint. With one shorter than a device descriptor
// some hosts end the first request after its first packet.
inline constexpr std::size_t packet_bytes = 64;

// What an event tells.
enum class happened : std::uint8_t {
  none,
  reset,    // of the bus: the host begins anew
  asleep,   // nothing has come for 3 ms: the host sleeps, or the cable is out
  awake,    // and here it is again
  setup,    // `setup`, and `doubtful`
  sent,     // the host has the packet of `endpoint`
  received, // a packet of `size` bytes came to `endpoint`
  frame,    // a millisecond has begun
};

// One thing that happened on the cable. The fields that `what` does not name are 0.
struct event {
  happened what = happened::none;
  std::uint8_t endpoint = 0;
  std::uint8_t size = 0;
  bool doubtful = false;
  usb::setup_packet setup{};
};

// The driver of a controller, as above.
template <class C>
concept device_controller = requires(C& c, bool on, std::uint8_t n, usb::transfer_type type,
                                     std::span<const std::byte> bytes, std::span<std::byte> out) {
  { c.connect(on) } noexcept -> std::same_as<void>;
  { c.set_address(n) } noexcept -> std::same_as<void>;
  { c.open(n, type) } noexcept -> std::same_as<void>;
  { c.close() } noexcept -> std::same_as<void>;
  { c.send(n, bytes) } noexcept -> std::same_as<void>;
  { c.receive(n) } noexcept -> std::same_as<void>;
  { c.read(n, out) } noexcept -> std::same_as<void>;
  { c.stall(n) } noexcept -> std::same_as<void>;
  { c.unstall(n) } noexcept -> std::same_as<void>;
  { c.revoke(n) } noexcept -> std::same_as<bool>;
  { c.watch_frames(on) } noexcept -> std::same_as<void>;
  { c.next_event() } noexcept -> std::same_as<event>;
};

} // namespace vtr::usb_device
