// Adapters connecting protocol clients to the stack's interface: the DHCP host (applies a
// lease, probes for address conflicts) and the address callback used by the mDNS responder.
#pragma once

#include <algorithm>
#include <array>
#include <span>
#include <tuple>
#include <vtr/net/stack.hpp>

namespace vtr::net {

class dhcp_host_adapter {
public:
  explicit dhcp_host_adapter(stack& s) noexcept : s_(&s) {}
  // Applies the address, the default router and, if the lease carries them, the interface
  // MTU (option 26) and the static routes (option 121); a renewal applies them again.
  template <class Lease>
  void bind(const Lease& l) noexcept {
    s_->configure({l.address, l.prefix_length, l.router});
    if constexpr (requires { l.mtu; })
      s_->set_interface_mtu(l.mtu);
    if constexpr (requires { l.routes; }) {
      std::array<ip::route, std::tuple_size_v<decltype(l.routes)>> r{};
      for (std::size_t i = 0; i < l.route_count && i < r.size(); ++i)
        r[i] = {l.routes[i].destination, l.routes[i].prefix_length, l.routes[i].router};
      s_->set_routes(std::span(r).first(std::min<std::size_t>(l.route_count, r.size())));
    }
  }
  void unbind() noexcept {
    s_->configure({});
    s_->set_interface_mtu(0);
    s_->set_routes({});
  }
  void probe(io::ipv4_address a) noexcept { s_->probe_address(a); }
  void probe_done() noexcept { s_->end_probe(); }
  [[nodiscard]] bool conflict() const noexcept { return s_->probe_conflict(); }

private:
  stack* s_;
};

// Tells `client` (a dhcp::client) when the stack loses its address to another host
// (RFC 5227 2.4), so it starts discovery again.
template <class Client>
void report_address_loss(stack& s, Client& client) noexcept {
  s.set_address_lost_hook([](void* ctx) noexcept { static_cast<Client*>(ctx)->address_lost(); },
                          &client);
}

// For mdns::address_fn: the interface's current address (any() while unconfigured).
// The context must point at the `stack` itself: pass a `stack*`, not a `sized_stack<L>*`,
// whose stack base is not at offset 0 (its storage comes first).
inline io::ipv4_address interface_address(void* ctx) noexcept {
  return static_cast<stack*>(ctx)->interface().address;
}
// For mdns::config::on_link: whether `a` is on the interface's subnet.
inline bool interface_on_link(void* ctx, io::ipv4_address a) noexcept {
  return static_cast<stack*>(ctx)->interface().on_link(a);
}

} // namespace vtr::net
