// Adapters connecting protocol clients to the stack's interface: the DHCP host (applies a
// lease, probes for address conflicts), the link-local host (claims a 169.254/16 address)
// and the address callback used by the mDNS responder.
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
  // MTU (option 26) and the static routes (option 121); a renewal applies them again. The
  // interface is configured again only when its address, prefix or router changes (or the
  // address was lost): that clears the ARP cache and announces the address (RFC 5227 2.3),
  // which a renewal of the same lease must not do (review P9A-8).
  template <class Lease>
  void bind(const Lease& l) noexcept {
    const ip::interface_config& now = s_->interface();
    if (!(now.address == l.address && now.prefix_length == l.prefix_length &&
          now.gateway == l.router) ||
        s_->address_lost())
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

// One prober's share of the stack's probe series (stack::probe_address), for a stack with
// two probers: a DHCP client probing a lease (RFC 5227 2.1.1) and the link-local agent
// (RFC 3927 2.2). The stack runs one series; a series this prober did not start is not
// its own: conflict() never reports another's verdict, done() never ends another's, and
// taken() tells this prober that another's series runs or replaced its own, so it waits
// and probes again from the start (the link-local agent does; a DHCP client's probe always
// starts its series, replacing the agent's). A stack with one prober needs none of it.
class probe_series {
public:
  // `net` must outlive this.
  explicit probe_series(stack& net) noexcept : s_(&net) {}
  // Sends a probe for `address`; the first, or one for another address, starts the series.
  void probe(io::ipv4_address address) noexcept {
    mine_ = address;
    s_->probe_address(address);
  }
  // Whether this prober's series saw its address claimed or probed by another host.
  [[nodiscard]] bool conflict() const noexcept {
    return !mine_.is_any() && s_->probing() == mine_ && s_->probe_conflict();
  }
  // Ends this prober's series, if it is still the stack's.
  void done() noexcept {
    if (!mine_.is_any() && s_->probing() == mine_)
      s_->end_probe();
    mine_ = {};
  }
  // The stack's series is not this prober's: another's runs, or replaced this one's.
  [[nodiscard]] bool taken() const noexcept { return s_->probing() != mine_; }

private:
  stack* s_;
  io::ipv4_address mine_{}; // the address of the series this prober started; done() clears
};

// The IPv4 link-local host (linklocal::host, decision 0112) on the stack: probes through
// its share of the stack's RFC 5227 series (probe_series: a DHCP client's series runs
// first, and the agent probes again once it ends), and the claimed address configured with
// prefix length 0 and no router, so every destination is on the link and is ARPed for (RFC
// 3927 2.6.2) and broadcast is 255.255.255.255 (2.8). unbind() drops the address only while
// it is still the interface's: a lease that replaced it stays.
class link_local_host_adapter {
public:
  // `net` must outlive the adapter.
  explicit link_local_host_adapter(stack& net) noexcept : s_(&net), series_(net) {}
  void probe(io::ipv4_address address) noexcept { series_.probe(address); }
  void probe_done() noexcept { series_.done(); }
  [[nodiscard]] bool conflict() const noexcept { return series_.conflict(); }
  // The agent's series is not the stack's (linklocal::agent then probes again later).
  [[nodiscard]] bool probe_taken() const noexcept { return series_.taken(); }
  void bind(io::ipv4_address address) noexcept {
    bound_ = address;
    s_->configure({address, 0, {}});
  }
  void unbind() noexcept {
    if (!bound_.is_any() && s_->interface().address == bound_)
      s_->configure({});
    bound_ = {};
  }
  // The address bound and not yet unbound (it may have been lost or replaced since).
  [[nodiscard]] io::ipv4_address bound() const noexcept { return bound_; }

private:
  stack* s_;
  probe_series series_;
  io::ipv4_address bound_{}; // set by bind, cleared by unbind
};

// Tells `client` (a dhcp::client) when the stack loses its address to another host
// (RFC 5227 2.4), so it starts discovery again.
template <class Client>
void report_address_loss(stack& s, Client& client) noexcept {
  s.set_address_lost_hook([](void* ctx) noexcept { static_cast<Client*>(ctx)->address_lost(); },
                          &client);
}

// The DHCPv6 host (dhcp6::dhcp6_host) on the native stack: the router advertisements'
// flags, the leased address added with its lifetimes (DAD checks it) and removed, and the
// DNS servers kept here for the composition to read (`dns()`).
class dhcp6_host_adapter {
public:
  explicit dhcp6_host_adapter(stack& s) noexcept : s_(&s) {}
  [[nodiscard]] bool managed() noexcept { return s_->ipv6_router_flags().managed; }
  [[nodiscard]] bool other() noexcept { return s_->ipv6_router_flags().other; }
  template <class Lease>
  void bind(const Lease& l) noexcept {
    (void)s_->set_ipv6_address(l.address, 128, l.preferred_until(), l.valid_until());
  }
  template <class Lease>
  void unbind(const Lease& l) noexcept {
    (void)s_->remove_ipv6_address(l.address);
  }
  [[nodiscard]] bool tentative(const io::ipv6_address& a) noexcept {
    const auto* slot = s_->find_ipv6_address(a);
    return slot != nullptr && slot->state == v6::address_state::tentative;
  }
  [[nodiscard]] bool duplicate(const io::ipv6_address& a) noexcept {
    const auto* slot = s_->find_ipv6_address(a);
    return slot == nullptr || slot->state == v6::address_state::duplicate;
  }
  template <class Other>
  void configure(const Other& o) noexcept {
    dns_count_ = static_cast<std::uint8_t>(std::min<std::size_t>(o.dns_count, dns_.size()));
    std::copy_n(o.dns.begin(), dns_count_, dns_.begin());
  }
  [[nodiscard]] std::span<const io::ipv6_address> dns() const noexcept {
    return {dns_.data(), dns_count_};
  }

private:
  stack* s_;
  std::array<io::ipv6_address, 3> dns_{};
  std::uint8_t dns_count_ = 0;
};

// Tells `client` (a dhcp6::client) when the router advertisements' Managed or Other flag
// changes, so an idle client starts.
template <class Client>
void report_router_flags(stack& s, Client& client) noexcept {
  s.set_router_flags_hook([](void* ctx) noexcept { static_cast<Client*>(ctx)->mode_changed(); },
                          &client);
}

// Fresh UDP sockets on ephemeral ports, one per DNS query (dns::socket_source, through
// net::legacy until the resolver converts). Throws as stack::udp_bind and udp6_bind.
struct udp_socket_source {
  using socket_type = udp_socket;
  stack* s;
  udp_socket open() { return s->udp_bind(0); }
};
struct udp6_socket_source {
  using socket_type = udp6_socket;
  stack* s;
  udp6_socket open() { return s->udp6_bind(0); }
};
// TCP connections to a server, for a resolver's retry of a truncated answer
// (dns::stream_source, RFC 7766): over IPv4, and dual-stack (an IPv4 server at its mapped
// address).
struct tcp_stream_source {
  using stream_type = tcp_stream;
  using endpoint_type = io::ipv4_endpoint;
  stack* s;
  stack::connect_awaiter connect(io::ipv4_endpoint to, io::cancel_token t) noexcept {
    return s->tcp_connect(to, t);
  }
  template <tcp_watch W> // the connect's wait for the SYN-ACK told to `watch`
  watched_awaiter<stack::connect_awaiter, W> connect(io::ipv4_endpoint to,
                                                     io::cancel_token token, W& watch) noexcept {
    return s->tcp_connect(to, token, watch);
  }
};
struct tcp6_stream_source {
  using stream_type = tcp6_stream;
  using endpoint_type = io::ipv6_endpoint;
  stack* s;
  stack::connect6_awaiter connect(io::ipv6_endpoint to, io::cancel_token t) noexcept {
    return s->tcp6_connect(to, t);
  }
};

// For mdns::address_fn: the interface's current address (any() while unconfigured).
// The context must point at the `stack` itself: pass a `stack*`, not a
// `protocol_stack<P, A>*`, whose stack base is not at offset 0 (its run's base comes first).
inline io::ipv4_address interface_address(void* ctx) noexcept {
  return static_cast<stack*>(ctx)->interface().address;
}
// For mdns::config::on_link: whether `a` is on the interface's subnet.
inline bool interface_on_link(void* ctx, io::ipv4_address a) noexcept {
  return static_cast<stack*>(ctx)->interface().on_link(a);
}
// For mdns::ipv6_options (the same context): the interface's usable IPv6 addresses, and
// whether an IPv6 address is on the link.
inline std::size_t interface_ipv6_addresses(void* ctx, std::span<io::ipv6_address> out) noexcept {
  std::size_t n = 0;
  for (const auto& a : static_cast<stack*>(ctx)->ipv6_addresses())
    if (a.usable() && n < out.size())
      out[n++] = a.address;
  return n;
}
inline bool interface_on_link6(void* ctx, const io::ipv6_address& a) noexcept {
  return static_cast<stack*>(ctx)->ipv6_on_link(a);
}

} // namespace vtr::net
