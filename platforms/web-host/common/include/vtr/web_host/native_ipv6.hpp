// What a host on the native stack (UEFI, the twin) runs for web::ipv6 (ipv6_option.hpp,
// decision 0108 item 29) beside the stack's own IPv6, which forms the link-local address
// and SLAAC's from the router advertisements (RFC 4862): the DHCPv6 client (RFC 8415,
// `dhcp6::client` over `net::dhcp6_host_adapter`) on port 546, in the mode the last
// advertisement asks (Managed: an address and the DNS servers; Other: the DNS servers only;
// neither: nothing sent), and a watch over the interface's usable addresses and DHCPv6's
// DNS servers, read once per `watch_period` (the stack has no hook for an address that
// passed DAD or expired): each change is reported (the event log's lines), told to the
// host's `Observer` (the UEFI console's line), and to the set's other parts through the
// hook `watch` installs (the mDNS responder's AAAA records). Each host wraps it in its
// option part (<vtr/web_host/host_ipv6.hpp>).
//
// Seeds: the DHCPv6 transaction IDs and jitter from the host's entropy (`seed`, no
// default). The stack's RFC 7217 secret is the host's (its ipv6_config).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/core/panic.hpp>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/web_host/ipv6_option.hpp>
#include <vtr/web_host/reports.hpp>

namespace vtr::web_host {

// The host's observer of address changes that does nothing.
struct no_ipv6_observer {
  void address_usable(const io::ipv6_address& /*address*/) const noexcept {}
};

static_assert(ipv6_view::max_dns == dhcp6::max_dns_servers);

// DHCPv6 and the address watch over the native stack `st` (the header comment), its
// coroutine frames from `Frames`, reporting to `Reports` (reports.hpp), telling `Observer`
// of each address that became usable. Built once and never moved (the client refers to the
// socket and the adapter).
template <class Frames, class Observer = no_ipv6_observer, class Reports = no_reports>
class native_ipv6 {
public:
  using socket_type = net::legacy::udp6_socket;
  using client_type = dhcp6::client<socket_type, exec::executor, net::dhcp6_host_adapter, Frames>;
  // How often the watch reads the addresses and the DNS servers.
  static constexpr time::duration watch_period = time::seconds(1);

  // `st`, `ex` and `frames` must outlive this. Binds port 546 on `st`; panics when the
  // stack has no IPv6 or the port cannot be bound (the host sized the stack from the
  // option's needs: a bug).
  native_ipv6(net::stack& st, exec::executor& ex, random::key seed, Frames& frames,
              Observer observer = {})
      : stack_(&st), ex_(&ex), socket_(bind_or_panic(st)), host_(st),
        client_(socket_, ex, host_, st.mac(), pool_, dhcp6::config{.seed = seed}, frames),
        observer_(observer) {
    net::report_router_flags(st, client_);
  }
  native_ipv6(const native_ipv6&) = delete;
  native_ipv6& operator=(const native_ipv6&) = delete;

  // Where the changes are reported from now on (the host, once its event log is built).
  void report_to(const Reports& reports) noexcept { reports_ = reports; }
  // `changed(context)` is called after each change the watch sees (the set's fan-out to its
  // other parts); null: none.
  void watch(void (*changed)(void* context) noexcept, void* context) noexcept {
    changed_ = changed;
    changed_context_ = context;
  }

  // The watch and the DHCPv6 client until `stop`; ends when the client has (it releases a
  // lease on the stop, RFC 8415 18.2.7).
  vtr::task<void> run(io::cancel_token stop) {
    ex_->spawn(watch_loop(stop));
    co_await client_.run(stop);
  }
  // The host's carrier hook: DHCPv6 confirms its lease, or asks again, on return.
  void link_changed(bool up) noexcept { client_.link_changed(up); }
  // Closes the socket, once run has ended: a host whose stack goes before this object (the
  // twin's) calls it while the stack is there.
  void close() noexcept { socket_.close(); }

  // What the watch last read.
  [[nodiscard]] const ipv6_view& view() const noexcept { return seen_; }
  [[nodiscard]] const dhcp6::client_stats& dhcp6_stats() const noexcept { return client_.stats(); }
  // With web::metrics: the DHCPv6 client's pool to the host's `registry`
  // (web_host::pool_registry).
  template <class Registry>
  void list_pools(Registry& registry) const noexcept {
    registry.add("dhcp6", pool_);
  }
  [[nodiscard]] const client_type& client() const noexcept { return client_; }

private:
  static socket_type bind_or_panic(net::stack& st) noexcept {
    if (!st.has_ipv6())
      vtr::panic("web host: web::ipv6 on a stack without IPv6 (no ipv6_addresses)");
    auto socket = net::legacy::udp6_bind(st, dhcp6::client_port);
    if (!socket)
      vtr::panic("web host: DHCPv6 cannot bind UDP port 546");
    return std::move(*socket);
  }

  // The view now: the stack's usable addresses and the adapter's DNS servers, sorted.
  ipv6_view read() noexcept {
    ipv6_view now;
    for (const auto& slot : stack_->ipv6_addresses())
      if (slot.usable() && now.address_count < now.addresses.size())
        now.addresses[now.address_count++] = slot.address;
    for (const auto& server : host_.dns())
      if (now.dns_count < now.dns.size())
        now.dns[now.dns_count++] = server;
    std::sort(now.addresses.begin(), now.addresses.begin() + now.address_count);
    std::sort(now.dns.begin(), now.dns.begin() + now.dns_count);
    return now;
  }
  // Reads the view at once and every watch_period until `stop`.
  vtr::task<void> watch_loop(io::cancel_token stop) {
    while (!stop.requested()) {
      look();
      co_await io::pause_until(*ex_, ex_->now() + watch_period, stop);
    }
  }
  static bool holds(std::span<const io::ipv6_address> set, const io::ipv6_address& a) noexcept {
    return std::find(set.begin(), set.end(), a) != set.end();
  }
  // Reports what changed since the last read, and tells the observer and the set.
  void look() noexcept {
    const ipv6_view now = read();
    if (now == seen_)
      return;
    for (const auto& a : seen_.usable())
      if (!holds(now.usable(), a))
        reports_.ipv6_address(a, false);
    for (const auto& a : now.usable())
      if (!holds(seen_.usable(), a)) {
        reports_.ipv6_address(a, true);
        observer_.address_usable(a);
      }
    for (const auto& server : now.dns_servers())
      if (!holds(seen_.dns_servers(), server))
        reports_.ipv6_dns(server);
    seen_ = now;
    if (changed_ != nullptr)
      changed_(changed_context_);
  }

  net::stack* stack_;
  exec::executor* ex_;
  // DHCPv6's messages, one send or receive at a time each; from the system pages on first use.
  paged_buffer_pool<> pool_{2048};
  socket_type socket_;           // port 546
  net::dhcp6_host_adapter host_; // the RA's flags, the lease, the DNS servers
  client_type client_;           // after the socket, pool and adapter it refers to
  [[no_unique_address]] Observer observer_;
  [[no_unique_address]] Reports reports_{};           // set by report_to
  ipv6_view seen_{};                                  // the last read; look() changes it
  void (*changed_)(void* context) noexcept = nullptr; // set by watch
  void* changed_context_ = nullptr;
};

} // namespace vtr::web_host
