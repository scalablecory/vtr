// udp_socket::send_as, the body of send_to (stack_udp.cpp) and send_from
// (stack_udp_from.cpp): each of those files includes it and instantiates it once, so
// send_to's code is the same whether a program links send_from or not.
#pragma once

#include <cstring>
#include <vtr/net/detail/stack_internal.hpp>
#include <vtr/udp/udp.hpp>

namespace vtr::net {

template <bool Given>
udp_socket::send_awaiter udp_socket::send_as(vtr::lease& buffer, io::ipv4_endpoint to,
                                             io::ipv4_address given) noexcept {
  auto* slot = s_ ? s_->udp(id_) : nullptr;
  if (!slot)
    return {{std::unexpected(io::error::closed), std::move(buffer)}};
  if (slot->refused) { // the peer's refusal of an earlier datagram, reported once
    slot->refused = false;
    return {{std::unexpected(io::error::connection_refused), std::move(buffer)}};
  }
  const std::size_t size = buffer.size();
  // DF is set on a datagram that fits the path MTU (RFC 1191; the interface MTU for
  // broadcast and multicast); a larger one goes in fragments, or is refused.
  const std::uint16_t mtu = to.address().is_broadcast() || to.address().is_multicast()
                                ? s_->caps_.mtu
                                : s_->path_mtu(to.address());
  const bool fits = size + udp::header_size + ip::header_size <= mtu;
  if ((!fits && slot->dont_fragment) || size + udp::header_size + ip::header_size > 65535)
    return {{std::unexpected(io::error::message_too_long), std::move(buffer)}};
  if (!to.address().is_broadcast() && !to.address().is_multicast() &&
      s_->next_hop(to.address()).is_any())
    return {{std::unexpected(io::error::network_unreachable), std::move(buffer)}};
  io::ipv4_address src = given;
  if constexpr (!Given)
    src = s_->cfg_.ip.address;
  const std::uint8_t ttl = slot->ttl ? slot->ttl : to.address().is_multicast() ? 1 : s_->cfg_.ttl;
  if (!fits) {
    std::byte h[udp::header_size];
    udp::write_header(h, slot->port, to.port(), src, to.address(), buffer.bytes());
    if (!s_->send_ipv4_fragments(ip::proto::udp, to.address(), ttl, s_->cfg_.tos, h, buffer.bytes(),
                                 mtu))
      return {{std::unexpected(io::error::no_buffer_space), std::move(buffer)}};
    return {{size, std::move(buffer)}};
  }
  vtr::lease f = s_->begin_ipv4(udp::header_size + size);
  if (f.empty())
    return {{std::unexpected(io::error::no_buffer_space), std::move(buffer)}};
  auto seg = f.append(static_cast<std::uint32_t>(udp::header_size + size));
  std::memcpy(seg.data() + udp::header_size, buffer.bytes().data(), size);
  udp::finish(seg, slot->port, to.port(), src, to.address(), s_->caps_.tx_checksum_offload);
  s_->finish_ipv4(f, ip::proto::udp, src, to.address(), ttl);
  s_->send_ipv4(std::move(f), to.address());
  return {{size, std::move(buffer)}};
}

} // namespace vtr::net
