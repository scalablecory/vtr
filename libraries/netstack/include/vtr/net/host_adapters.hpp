// Adapters connecting protocol clients to the stack's interface: the DHCP host (applies a
// lease, probes for address conflicts) and the address callback used by the mDNS responder.
#pragma once

#include <vtr/net/stack.hpp>

namespace vtr::net {

class dhcp_host_adapter {
public:
  explicit dhcp_host_adapter(stack& s) noexcept : s_(&s) {}
  template <class Lease>
  void bind(const Lease& l) noexcept {
    s_->configure({l.address, l.prefix_length, l.router});
  }
  void unbind() noexcept { s_->configure({}); }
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
