// The UEFI host's part for web::ntp (decision 0108 items 8 to 12), which <vtr/web/ntp.hpp>
// includes: the common NTP service (<vtr/web_host/ntp_service.hpp>) on the machine's stack
// and executor, resolving the pool's name through a resolver of its own that follows the
// lease's DNS server (lease_resolver), both keyed from the root generator. The pool starts
// once a lease names a DNS server: until then it would only fail its lookups and back off.
// The part learns of the lease through the host's address_changed hook (and with
// web::ipv6, ipv6_changed), so it takes no timer wakeups before it.
// The clock starts at the firmware's RTC (platform::rtc_seconds, rtc_seed.hpp) and gives
// its time, not synchronized, until NTP sets it; an RTC that fails or reads an implausible
// time leaves it without a time until then, which the event log says.
// With web::event_log the service's events and each answer go to the log (the set points
// the part at it, report_to).
#pragma once

#include <expected>
#include <string_view>
#include <type_traits>
#include <vtr/dns/resolver.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web_host/hook_signal.hpp>
#include <vtr/web_host/ipv6_option.hpp>
#include <vtr/web_host/listed_resolver.hpp>
#include <vtr/web_host/ntp_option.hpp>
#include <vtr/web_host/ntp_service.hpp>
#include <vtr/web_host/rtc_seed.hpp>
#include <vtr/web_host/uefi.hpp>
#include <vtr/web_host/uefi_routes.hpp>
#include <vtr/web_host/uefi_services.hpp>

namespace vtr::web::uefi_host {

// The NTP part of a service set over `Context` (<vtr/web_host/uefi_services.hpp>). With
// web::ipv6 in the set its sockets are dual-stack: the resolver asks the lease's DNS server
// (mapped) and DHCPv6's (web_host::listed_resolver over the IPv6 part's view), the pool
// takes AAAA then A records (dns::named_pool), and the sources are polled over either
// family.
template <class Context>
class option_part<web::ntp, Context> {
public:
  static constexpr bool dual = Context::template has<ipv6>;
  using reports_type = reports_of<Context>;
  using sockets_type =
      std::conditional_t<dual, net::legacy::udp6_socket_source, net::legacy::udp_socket_source>;
  using base_type = dns::resolver<sockets_type, exec::executor, 4>;
  using lookup_type = std::conditional_t<dual, web_host::listed_resolver<base_type, reports_type>,
                                         lease_resolver<base_type, reports_type>>;
  // With web::stability the service keeps the clock's stability record (decision 0116).
  using stability_type =
      typename web_host::stability_record_for<Context::template has<web::stability>>::type;
  using service_type = web_host::ntp_service<sockets_type, exec::executor, lookup_type,
                                             reports_type, stability_type>;
  explicit option_part(const Context& context)
      : running_(&context.running), sockets_(source(context.running.stack)),
        base_(sockets_, context.running.ex, resolver_pool_,
              dns::config{.seed = context.running.new_key()}),
        following_(lookup(base_, context.running.host)),
        service_(sockets_, context.running.ex, following_, context.template option<web::ntp>(),
                 context.running.new_key()) {
    // The firmware's RTC as the clock's start (rtc_seed.hpp): the first step is then its
    // error, not years.
    const auto read = platform::rtc_seconds();
    const web_host::rtc_seed seeded = web_host::seed_clock(
        service_.clock(), read ? std::expected<std::int64_t, std::string_view>(*read)
                               : std::unexpected(uefi::describe(read.error())));
    if constexpr (web_host::reports_anything<reports_type>)
      seed_ = seeded;
  }
  option_part(const option_part&) = delete;
  option_part& operator=(const option_part&) = delete;

  // Where the service's events and the answers go (the set, with web::event_log).
  void report_to(const reports_type& reports) noexcept
    requires web_host::reports_anything<reports_type>
  {
    following_.report_to(reports);
    service_.report_to(reports);
    web_host::report_seed(reports, seed_, service_.clock());
  }

  // With web::ipv6: where DHCPv6's DNS servers are (the set, once every part is built).
  void use_ipv6(const web_host::ipv6_view& view) noexcept
    requires dual
  {
    view_ = &view;
  }

  // The client's polls and the pool's upkeep once a lease (or with web::ipv6, DHCPv6)
  // names a DNS server, until `stop`. Until then it waits for the host's hooks
  // (hook_signal.hpp), not on a timer: the client, which has no server before the pool adds
  // one, would wake each second for nothing.
  vtr::task<void> run(io::cancel_token stop) {
    while (!stop.requested() && !has_server())
      co_await served_.wait(running_->ex, stop);
    if (stop.requested())
      co_return;
    running_->ex.spawn(service_.poll(stop));
    co_await service_.keep(stop);
  }
  // The host's hooks: after each lease bound or given up, and with web::ipv6 after each
  // change of DHCPv6's servers or the addresses; a run still waiting for a server looks
  // again. Once the pool runs its resolver reads the servers at each lookup.
  void address_changed() noexcept { served_.notify(); }
  void ipv6_changed() noexcept
    requires dual
  {
    served_.notify();
  }

  [[nodiscard]] web::wall_clock& clock() noexcept { return service_.clock(); }
  [[nodiscard]] const service_type& service() const noexcept { return service_; }
  // With web::metrics: the resolver's and the service's pools to the set's `registry`.
  template <class Registry>
  void list_pools(Registry& registry) const noexcept {
    registry.add("ntp dns", resolver_pool_);
    service_.list_pools(registry);
  }

private:
  static sockets_type source(net::stack& st) noexcept {
    if constexpr (dual)
      return sockets_type(net::udp6_socket_source{&st});
    else
      return sockets_type(net::udp_socket_source{&st});
  }
  lookup_type lookup(base_type& base, const console_dhcp_host& host) noexcept {
    if constexpr (dual) {
      (void)host;
      return lookup_type(base, &servers, this);
    } else {
      return lookup_type(base, host);
    }
  }
  // The DNS servers now (web_host::server_list_fn): the lease's, mapped, then DHCPv6's.
  static std::size_t servers(const void* self,
                             std::span<io::ipv6_address, web_host::max_listed_servers> out) noexcept
    requires dual
  {
    const auto* part = static_cast<const option_part*>(self);
    std::size_t count = 0;
    const io::ipv4_address leased = part->running_->host.dns_server();
    if (leased != io::ipv4_address{})
      out[count++] = io::ipv6_address::mapped(leased);
    if (part->view_ != nullptr)
      for (const auto& server : part->view_->dns_servers())
        if (count < out.size())
          out[count++] = server;
    return count;
  }
  [[nodiscard]] bool has_server() const noexcept {
    if constexpr (dual)
      return following_.has_servers();
    else
      return running_->host.dns_server() != io::ipv4_address{};
  }
  struct no_view {};

  machine* running_;
  paged_buffer_pool<> resolver_pool_{2048}; // from the system pages on first use
  sockets_type sockets_;
  base_type base_;
  lookup_type following_;
  service_type service_;         // after the resolver it refers to
  web_host::hook_signal served_; // the hooks' signal: a DNS server may have come
  // How the clock was seeded, for report_to (only with the event log).
  [[no_unique_address]] std::conditional_t<web_host::reports_anything<reports_type>,
                                           web_host::rtc_seed, web_host::no_rtc_seed> seed_{};
  // With web::ipv6: the IPv6 part's view (DHCPv6's DNS servers), set by use_ipv6.
  [[no_unique_address]] std::conditional_t<dual, const web_host::ipv6_view*, no_view> view_{};
};

// web::stability's part (<vtr/web/stability.hpp>): nothing of its own; the NTP part's
// service keeps the record.
template <class Context>
class option_part<web::stability, Context> {
  static_assert(Context::template has<web::ntp>, "web::stability needs web::ntp in the same set");

public:
  explicit option_part(const Context&) noexcept {}
};

} // namespace vtr::web::uefi_host
