// Split transactions for dwc2::host (USB 2.0 8.4.2 and 11.14 to 11.18): full- and low-speed
// devices behind a high-speed hub. host<splits<Bus>, Dma> is a host<Bus, Dma> with them; a
// host<Bus, Dma> has none of it, in code or in fields. Such a host is one that
// usb::hub_device enumerates every device through (`translates_transactions`, hub.hpp).
//
// Each packet to such a device is two transactions with the hub, whose transaction translator
// (TT) runs the slow one: a start split hands it the packet, and complete splits ask for
// the outcome (NYET: not yet). A channel does one of them for each time it is enabled, so the
// driver goes packet by packet, and wakes for each halt.
//
// Which hub and port: learned from the requests that succeed (decision 0231), as hal/xhci
// does. A port reset of a high-speed hub says where address 0 is until the next one, and
// SET_ADDRESS where the new address is. A hub that is itself behind a TT passes its own on.
// A reset of the root port forgets all.
//
// Interrupt endpoints (11.18.4): the start split goes in microframe 0 to 3 of a frame, so that
// its complete splits, two to four microframes later, are in that frame too. Transfers are not
// budgeted: a TT with more periodic traffic than fits a frame answers late, and the packet is
// tried again. A complete split that this driver was too late for is counted (`late`); the
// data the device had sent is lost then.
//
// Waiting: for the start of a (micro)frame the driver unmasks the core's SOF interrupt, eight
// a millisecond, for as long as a channel waits. A packet that the TT or the device refuses
// (NAK) is tried again at once three times, then each microframe (control) or frame (bulk).
//
// Cancellation: the TT keeps a bulk or control packet's buffer until its complete split was
// answered, and may have only one. So a transfer canceled between the two goes on with its
// complete splits until the TT answers or `split_drain_microframes` passed (`abandoned`), and
// then completes: with success if that was its last packet, as any transfer that ends first.
//
// Written from USB 2.0; the core's side (HCSPLT, the channel's halt with ACK or NYET, the sizes
// to program) from the behaviour of Linux's drivers/usb/dwc2, since the databook is not public.
// QEMU's model ignores HCSPLT and its hub is full speed: only the register model has tried it.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vtr/dwc2/dwc2.hpp>
#include <vtr/usb/host.hpp>

namespace vtr::dwc2 {

// Microframes a canceled bulk or control transfer waits for the TT's answer (10 ms).
inline constexpr unsigned split_drain_microframes = 80;
// Failures of one packet in a row that end its transfer (USB 2.0 8.6 and 11.17.1).
inline constexpr unsigned split_tries = 3;
// Refusals and NYETs of one packet that are asked again at once.
inline constexpr unsigned split_quick_tries = 3;
// A full- or low-speed packet's largest size, other than isochronous.
inline constexpr std::uint16_t split_max_packet = 64;

// What happened to the packets a host sent through TTs.
struct split_stats {
  std::uint64_t packets = 0; // moved through a TT
  std::uint64_t naks = 0, nyets = 0;
  std::uint64_t retries = 0;   // packets tried again after an error
  std::uint64_t late = 0;      // interrupt packets whose complete split came too late
  std::uint64_t abandoned = 0; // packets given up with no answer: the TT's buffer may stay taken
};

// The TT a device is behind: the hub's address and the port on it, from 1. Port 0: none.
struct split_route {
  std::uint8_t hub = 0, port = 0;
};

// What a host<splits<B>, Dma> keeps for its channels and its devices.
struct split_table {
  // The stage a channel runs in splits, and the packet of it that is under way.
  struct channel {
    split_route route{};
    bool active = false;       // the transfer's packets go as splits
    bool complete = false;     // the TT has the packet: the next transaction is a complete split
    bool waiting = false;      // not enabled: `due` is the microframe to go on in
    bool stopping = false;     // canceled, with the TT's answer outstanding until `give_up`
    std::uint8_t errors = 0;   // of this packet, in a row
    std::uint8_t refusals = 0; // NAKs and NYETs since the last packet that moved
    std::uint16_t due = 0, give_up = 0;
    std::uint16_t started = 0;           // an interrupt packet's start split: its microframe
    std::uint32_t address = 0;           // the stage's buffer for the device
    std::uint32_t pid = 0;               // this packet's
    std::uint32_t size = 0;              // this packet's bytes (IN: room for them)
    std::uint32_t done = 0, packets = 0; // of the stage, moved
  };
  std::array<channel, max_channels> channels{};
  std::array<split_route, 128> routes{}; // by device address
  split_route reset{};                   // the device at address 0
  bool on_sof = false;                   // the SOF interrupt is unmasked: a channel waits
  split_stats stats{};
};

// The registers of a core whose host does split transactions.
template <regs::bus B>
struct splits : B {
  using split_table = dwc2::split_table; // what host looks for
  constexpr splits() noexcept = default;
  constexpr splits(B registers) noexcept : B(registers) {}
};

} // namespace vtr::dwc2

#include <vtr/dwc2/detail/splits_impl.hpp> // IWYU pragma: export
