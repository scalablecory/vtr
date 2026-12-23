// The transaction translator of a high-speed usb::testing::hub_model, for sim_dwc2.hpp's
// split transactions: what the hub has of the packets that start splits handed it, and when
// it answers complete splits (USB 2.0 11.14 to 11.18). Each hub has one TT with one
// bulk/control buffer, as a single-TT hub may have (11.14.1), and any number of interrupt
// packets.
//  - Bulk and control: a start split is taken (ACK) while the buffer is free or holds the same
//    endpoint's packet, else refused (NAK). The device's answer is there at the complete split
//    after `slow` microframes; NYET before that.
//  - Interrupt: the answer is there from the second to the fourth microframe after the start
//    split's, in the same frame. A complete split after that finds nothing (NYET), and what the
//    device had sent is lost, with its toggle advanced. One before that is a violation.
// Not modelled: the TT's own periodic budget, isochronous splits, a hub with a TT per port, and
// Clear_TT_Buffer.
#pragma once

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

struct tt_model {
  // One packet a TT has.
  struct packet {
    std::uint8_t address = 0, endpoint = 0;
    bool in = false;
    std::uint32_t started = 0; // the microframe of its start split
    std::uint32_t outcome = 0; // an OUT's: how the device answered (HCINT bits)
    bool operator==(const packet& o) const {
      return address == o.address && endpoint == o.endpoint && in == o.in;
    }
  };
  // --- faults ------------------------------------------------------------------------------
  std::uint32_t slow = 0;      // microframes a bulk or control packet takes
  bool never = false;          // complete splits are answered NYET for good
  unsigned refuse_starts = 0;  // the next N bulk or control start splits get a NAK
  unsigned lose_starts = 0;    // the next N start splits get no answer
  unsigned lose_completes = 0; // the next N complete splits get no answer
  // --- counts ------------------------------------------------------------------------------
  std::uint64_t starts = 0, completes = 0, nyets = 0, start_naks = 0, expired = 0;

  std::map<std::uint8_t, packet> buffer;                          // bulk and control, by hub
  std::map<std::pair<std::uint8_t, std::uint8_t>, packet> frames; // interrupt, by device and ep
};

} // namespace vtr::dwc2::testing
