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
  [[nodiscard]] bool conflict() const noexcept { return s_->probe_conflict(); }

private:
  stack* s_;
};

// For mdns::address_fn: the interface's current address (any() while unconfigured).
inline io::ipv4_address interface_address(void* ctx) noexcept {
  return static_cast<stack*>(ctx)->interface().address;
}

} // namespace vtr::net
