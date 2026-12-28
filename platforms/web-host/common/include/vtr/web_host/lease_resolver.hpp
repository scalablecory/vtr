// A resolver that follows a DHCP lease's DNS server, read at each lookup: the UEFI host's
// fetcher and NTP part resolve through it (uefi/include/vtr/web_host/uefi_routes.hpp names
// its host, console_dhcp_host). Before the first lease, and while the lease names none, a
// lookup answers no_servers at once, without asking. Each answer, that one included, goes
// to the resolver's reports (reports.hpp).
#pragma once

#include <cstdint>
#include <span>
#include <vtr/coro/task.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/web_host/lookup_waits.hpp>

namespace vtr::web_host {

// `Resolver` (a dns::connector's resolver, with set_servers) given `Host`'s DNS server
// (`io::ipv4_address dns_server()`, unspecified when there is none) whenever that changed,
// before each lookup; each answer reported to `Reports`.
template <class Resolver, class Host, class Reports>
class lease_resolver {
public:
  using endpoint = typename Resolver::endpoint;
  // `resolver` and `host` must outlive this.
  lease_resolver(Resolver& resolver, const Host& host) noexcept
      : resolver_(&resolver), host_(&host) {}

  // Where the answers go from now on (the host, once its event log is built).
  void report_to(const Reports& reports) noexcept { reports_ = reports; }

  // As Resolver::resolve, with the server from the current lease; no_servers without one.
  // `parent`, when given, is the operation the lookup is for (a web::cause from
  // dns::connector's context), passed to the report.
  // Throws: what Resolver::resolve throws.
  template <class... Parent>
  vtr::task<dns::result> resolve(const char* name, std::uint16_t type, io::cancel_token stop,
                                 Parent... parent)
    requires(sizeof...(Parent) <= 1)
  {
    const io::ipv4_address server = host_->dns_server();
    if (server != current_) {
      current_ = server;
      const io::ipv4_endpoint to{server, dns::server_port};
      resolver_->set_servers(server == io::ipv4_address{} ? std::span<const io::ipv4_endpoint>{}
                                                          : std::span(&to, 1));
    }
    // The lookup is an operation in the event log (decision 0244): its start before, its
    // answer after.
    auto op = reports_.lookup_started(name, type, parent...);
    dns::result answer;
    if (server == io::ipv4_address{}) {
      answer.code = dns::status::no_servers;
    } else if constexpr (reports_waits<Resolver, Reports, decltype(op)>) { // lookup_waits.hpp
      reported_waits<Reports, decltype(op)> watch{&reports_, &op};
      answer = co_await resolver_->resolve(name, type, stop, watch);
    } else {
      answer = co_await resolver_->resolve(name, type, stop);
    }
    reports_.answered(op, name, type, answer);
    co_return answer;
  }

private:
  Resolver* resolver_;
  const Host* host_;
  io::ipv4_address current_{};              // the server last given to the resolver
  [[no_unique_address]] Reports reports_{}; // set by report_to
};

} // namespace vtr::web_host
