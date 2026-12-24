// udp_socket::send_from: a UDP datagram from a given IPv4 source (stack.hpp), checked here
// and sent by send_to's body (send_as, stack_udp.cpp).
#include <vtr/net/detail/stack_internal.hpp>

namespace vtr::net {

udp_socket::send_awaiter udp_socket::send_from(vtr::lease buffer, io::ipv4_address source,
                                               io::ipv4_endpoint to, io::cancel_token) noexcept {
  // The interface's address, or 0.0.0.0 to the limited broadcast (stack.hpp).
  const bool own = s_ != nullptr && !source.is_any() && source == s_->cfg_.ip.address;
  const bool starting = source.is_any() && to.address().is_broadcast();
  if (!own && !starting)
    return {{std::unexpected(io::error::invalid_argument), std::move(buffer)}};
  return send_as(buffer, to, source);
}

} // namespace vtr::net
