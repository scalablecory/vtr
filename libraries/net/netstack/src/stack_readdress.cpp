// The stack on a device with another hardware address: an adapter that was replaced while the
// stack ran. Linked only by a call of set_mac.
#include <utility>
#include <vtr/net/detail/stack_internal.hpp>

namespace vtr::net {

using namespace internal;

void stack::set_mac(io::mac_address mac) noexcept {
  cfg_.mac = mac;
  if (!cfg_.ip.configured()) {
    // The address went with the old identity. What still names it as its source would leave
    // through the next address's gateway.
    drop_orphaned_pending(); // configure() cleared the resolutions
    if (hooks_->tcp_abort_all) {
      // With no prefix every peer is on the link, and a reset would wait there for its
      // resolution. With all of them no peer is, and it is dropped.
      const std::uint8_t prefix = std::exchange(cfg_.ip.prefix_length, std::uint8_t{32});
      hooks_->tcp_abort_all(*this);
      cfg_.ip.prefix_length = prefix;
    }
    return;
  }
  for (auto& p : pending_) // their headers have the address before, after the destination
    if (!p.frame.empty())
      ethernet::store_mac(p.frame.bytes().data() + mac.bytes.size(), mac);
  // As for a new address of ours (RFC 5227 2.3): neighbors take the mapping at once.
  send_arp(ethernet::arp_op::request, io::mac_address::broadcast(), cfg_.ip.address, {},
           cfg_.ip.address);
  announce_at_ = clock_.now() + announce_interval;
  note_deadline(announce_at_);
  // A switch that watches membership knows none on the new port.
  if (igmp_ && igmp_->readdress)
    igmp_->readdress(*this);
}

} // namespace vtr::net
