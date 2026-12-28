// The transaction translator of a high-speed usb::testing::hub_model, for sim_dwc2.hpp's
// split transactions: what the hub has of the packets that start splits handed it, and when
// it answers complete splits (USB 2.0 11.14 to 11.18). Each hub has one TT with one
// bulk/control buffer, as a single-TT hub may have (11.14.1), and any number of interrupt
// packets. Not for images.
//  - Bulk and control: a start split is taken (ACK) while the buffer is free, else refused (NAK).
//    One for the endpoint whose packet it has is taken for a repeat: ACK, and the packet stays
//    what it was. The device's answer is there at the complete split after `slow` microframes;
//    NYET before that. Clear_TT_Buffer frees the buffer of the endpoint and direction it names.
//  - Interrupt: the packets run one after another from the microframe after the start split's,
//    each for as long as its worst case on the bus (5.11.3). The answer is there after that, up
//    to the fourth microframe after the start split's. After that it is dropped: what the device
//    had sent by then is lost, with its toggle advanced, and a complete split finds nothing
//    (NYET). One before the second microframe is a violation.
// Not modelled: a bulk or control packet that delays an interrupt one, isochronous splits, and a
// hub with a TT per port.
#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <vtr/usb/testing/sim_host.hpp>

namespace vtr::dwc2::testing {

// The hub and port whose TT a packet to a device goes through; hub 0: none.
struct tt_route {
  std::uint8_t hub = 0, port = 0;
  bool operator==(const tt_route&) const = default;
};

// The way to the device at `address` under `from`, or nothing if none is there. The TT is that
// of the last high-speed hub on the way.
inline std::optional<tt_route> route_to(usb::testing::function& from, std::uint8_t address,
                                        tt_route so_far = {}) {
  if (from.address == address)
    return so_far;
  auto* hub = dynamic_cast<usb::testing::hub_model*>(&from);
  if (hub == nullptr)
    return std::nullopt;
  for (std::uint8_t i = 1; i < hub->port_.size(); ++i) {
    auto& p = hub->port_[i];
    if (p.child == nullptr || !p.enabled || !p.powered)
      continue;
    const tt_route next = hub->speed == usb::speed::high && p.child->speed != usb::speed::high
                              ? tt_route{hub->address, i}
                              : so_far;
    if (auto found = route_to(*p.child, address, next))
      return found;
  }
  return std::nullopt;
}

// What the translators of all hubs hold (above), and the faults they have.
struct tt_model {
  // One packet a TT has.
  struct packet {
    std::uint8_t address = 0, endpoint = 0;
    bool in = false;
    std::uint32_t started = 0; // the microframe of its start split
    std::uint32_t outcome = 0; // an OUT's: how the device answered (HCINT bits)
    double ready = 0;          // an interrupt packet's: the microframe its answer is there
    std::uint16_t room = 0;    // an interrupt IN's: the most bytes that the device may send
    bool dropped = false;      // an interrupt packet's: its frame has ended
    bool operator==(const packet& o) const {
      return address == o.address && endpoint == o.endpoint && in == o.in;
    }
  };
  // --- faults ------------------------------------------------------------------------------
  std::uint32_t slow = 0;     // microframes a bulk or control packet takes
  bool never = false;         // complete splits are answered NYET for good
  unsigned refuse_starts = 0; // the next N bulk or control start splits get a NAK
  unsigned lose_starts = 0;   // the next N start splits get no answer
  unsigned lose_acks = 0;     // the next N are taken, and the answer is lost
  unsigned overrun_acks = 0;  // the next N are taken, and the core says that they overran the frame
  unsigned lose_completes = 0; // the next N complete splits get no answer
  unsigned skip_starts = 0;    // the core sends none of the next N interrupt start splits
  // --- counts ------------------------------------------------------------------------------
  std::uint64_t starts = 0, completes = 0, nyets = 0, start_naks = 0, expired = 0;

  std::map<std::uint8_t, packet> buffer;                          // bulk and control, by hub
  std::map<std::pair<std::uint8_t, std::uint8_t>, packet> frames; // interrupt, by device and ep
  std::map<std::uint8_t, double> free_at; // by hub: the microframe its last interrupt packet ends

  // An interrupt packet's time on the device's bus, in microframes: a low-speed one's is mostly
  // the preamble and the hub's set-up, at 1.5 Mb/s; both with every bit stuffed that can be.
  static double duration(bool low_speed, unsigned bytes) {
    const double bits = 3.167 + 8.0 * 7 / 6 * bytes;
    return (low_speed ? 64.06 + 0.67 + 0.67667 * bits : 9.107 + 0.08354 * bits) / 125;
  }
  void run_periodic(packet& taken, std::uint8_t hub, bool low_speed, unsigned bytes) {
    double& free = free_at[hub];
    free = std::max(free, taken.started + 1.0) + duration(low_speed, bytes);
    taken.ready = free;
  }
  // Clear_TT_Buffer to `hub` with wValue `value` (11.24.2.3).
  void clear(std::uint8_t hub, std::uint16_t value) {
    const auto held = buffer.find(hub);
    if (held != buffer.end() && held->second.address == ((value >> 4) & 0x7f) &&
        held->second.endpoint == (value & 0xf) && held->second.in == ((value >> 15) != 0))
      buffer.erase(held);
  }
};

} // namespace vtr::dwc2::testing
