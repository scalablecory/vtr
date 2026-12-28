// A resolver over IPv6 (dual-stack) sockets whose servers are the host's current list
// (web::ipv6, decision 0108 item 29): the NTP service's under web::ipv6 on a host with the
// native stack, where the servers come from two places that change on their own, the DHCP
// lease (an IPv4 server, given mapped) and DHCPv6 (IPv6 servers). Before each lookup it
// reads the list through the host's function and gives `Resolver` the servers when they
// changed; with none it answers no_servers without asking. Each answer is reported to
// `Reports` (reports.hpp).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <vtr/coro/task.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/web_host/lookup_waits.hpp>
#include <vtr/web_host/reports.hpp>

namespace vtr::web_host {

// The most servers a listed_resolver gives its resolver (dns::resolver asks up to three).
inline constexpr std::size_t max_listed_servers = 3;

// The host's servers now: fills `out` (IPv4 ones mapped), returns how many.
using server_list_fn = std::size_t (*)(
    const void* context, std::span<io::ipv6_address, max_listed_servers> out) noexcept;

// `Resolver` (a dns::resolver over IPv6 endpoints) asking the host's current servers (the
// header comment).
template <class Resolver, class Reports = no_reports>
class listed_resolver {
public:
  using endpoint = typename Resolver::endpoint;
  static_assert(std::is_same_v<endpoint, io::ipv6_endpoint>);

  // `resolver` and `context` must outlive this; `servers` may be null until `list_from`.
  listed_resolver(Resolver& resolver, server_list_fn servers = nullptr,
                  const void* context = nullptr) noexcept
      : resolver_(&resolver), servers_(servers), context_(context) {}

  // Where the list comes from from now on.
  void list_from(server_list_fn servers, const void* context) noexcept {
    servers_ = servers;
    context_ = context;
  }
  // Where the answers go from now on (the host, once its event log is built).
  void report_to(const Reports& reports) noexcept { reports_ = reports; }

  // Whether the host has a server now.
  [[nodiscard]] bool has_servers() const noexcept {
    std::array<io::ipv6_address, max_listed_servers> now{};
    return read(now) != 0;
  }

  // As Resolver::resolve, asking the host's servers now. `parent`, when given, is the
  // operation the lookup is for (a web::cause from dns::connector's context), passed to the
  // report.
  template <class... Parent>
  vtr::task<dns::result> resolve(const char* name, std::uint16_t type, io::cancel_token stop,
                                 Parent... parent)
    requires(sizeof...(Parent) <= 1)
  {
    std::array<io::ipv6_address, max_listed_servers> now{};
    const std::size_t count = read(now);
    if (count != given_ || !std::equal(now.begin(), now.begin() + count, current_.begin())) {
      given_ = count;
      current_ = now;
      std::array<io::ipv6_endpoint, max_listed_servers> to{};
      for (std::size_t i = 0; i < count; ++i)
        to[i] = {now[i], dns::server_port};
      resolver_->set_servers(std::span<const io::ipv6_endpoint>(to.data(), count));
    }
    // The lookup is an operation in the event log (decision 0244): its start before, its
    // answer after.
    auto op = reports_.lookup_started(name, type, parent...);
    dns::result answer;
    if (count == 0) {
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
  std::size_t read(std::span<io::ipv6_address, max_listed_servers> out) const noexcept {
    return servers_ != nullptr ? std::min(servers_(context_, out), max_listed_servers) : 0;
  }

  Resolver* resolver_;
  server_list_fn servers_;
  const void* context_;
  std::array<io::ipv6_address, max_listed_servers> current_{}; // the list last given
  std::size_t given_ = 0;                                      // how many of it
  [[no_unique_address]] Reports reports_{};                    // set by report_to
};

} // namespace vtr::web_host
