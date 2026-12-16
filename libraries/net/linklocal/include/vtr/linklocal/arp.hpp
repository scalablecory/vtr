// RFC 3927 2.5's last rule for what a host sends: an ARP packet whose sender IPv4 address
// is link-local goes as link-layer broadcast, not unicast, so that a host whose address
// conflicts sees it (and so do hosts whose ARP caches hold the old mapping). The stack
// already broadcasts its probes, announcements and requests; its replies (and any unicast
// request) are unicast, so a
// composition with the link-local option passes its frames through
// broadcast_link_local_arp on their way to the device (netstack's
// `attach_device<Edit>`, decision 0112), and one without it pays nothing.
#pragma once

#include <cstddef>
#include <span>

namespace vtr::linklocal {

// Rewrites `frame` (an untagged Ethernet II frame as the stack sends it) in place: when it
// is an ARP packet over Ethernet and IPv4 whose sender address is in 169.254/16 (a reply,
// or a unicast request such as a cache refresh), its destination becomes the broadcast
// address. Any other frame, and one too short to hold an ARP packet, is left as it is.
constexpr void broadcast_link_local_arp(std::span<std::byte> frame) noexcept {
  // Ethernet: destination 0-5, source 6-11, type 12-13. ARP (RFC 826) from 14: hardware
  // type 14-15, protocol 16-17, lengths 18-19, operation 20-21, sender MAC 22-27, sender
  // IPv4 address 28-31.
  constexpr std::size_t sender_ip = 28;
  if (frame.size() < sender_ip + 4)
    return;
  const auto at = [&](std::size_t i) { return static_cast<unsigned>(frame[i]); };
  const bool arp = at(12) == 0x08 && at(13) == 0x06;
  const bool ethernet_ipv4 = at(14) == 0x00 && at(15) == 0x01 && at(16) == 0x08 && at(17) == 0x00 &&
                             at(18) == 6 && at(19) == 4;
  const bool link_local = at(sender_ip) == 169 && at(sender_ip + 1) == 254;
  if (!(arp && ethernet_ipv4 && link_local))
    return;
  for (std::size_t i = 0; i < 6; ++i)
    frame[i] = std::byte{0xff};
}

} // namespace vtr::linklocal
