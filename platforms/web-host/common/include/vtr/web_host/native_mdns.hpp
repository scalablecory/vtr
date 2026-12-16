// The mDNS responder a host on the native stack (UEFI, the twin) runs for web::mdns
// (mdns_option.hpp, decision 0104): its socket on port 5353 joined to 224.0.0.251, its
// buffers, and the DNS-SD instances for the table's ports. The address comes from the
// stack, read when the host says it changed (address_changed: the responder never polls),
// and only on-link sources are answered by unicast (RFC 6762 5.5, 11). Each host wraps it
// in its option part (<vtr/web_host/host_mdns.hpp>).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <type_traits>
#include <vtr/core/panic.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/web_host/mdns_option.hpp>
#include <vtr/web_host/reports.hpp>

namespace vtr::web_host {

// The ports the responder advertises: HTTP's, and HTTPS's when the table is served on it
// (0: not).
struct served_ports {
  std::uint16_t http = 80;
  std::uint16_t https = 0;
};

namespace detail {
inline io::ipv4_address stack_address(void* stack) noexcept {
  return static_cast<const net::stack*>(stack)->interface().address;
}
inline bool stack_on_link(void* stack, io::ipv4_address a) noexcept {
  return static_cast<const net::stack*>(stack)->interface().on_link(a);
}
// What the event log calls a responder state.
constexpr std::string_view describe(vtr::mdns::state now) noexcept {
  switch (now) {
  case vtr::mdns::state::waiting_address:
    return "waits for an address";
  case vtr::mdns::state::probing:
    return "probing";
  case vtr::mdns::state::announcing:
    return "announcing";
  case vtr::mdns::state::serving:
    return "serving";
  }
  return "unknown";
}

// `Inner` (an mDNS observer) with each state change also reported to `*reports`: whether
// the hostname is the one asked for (`wanted`) says whether a conflict renamed it. Each
// change of the responder's addresses is reported too, as its cause.
template <class Inner, class Reports>
struct reported_states {
  Inner inner;
  const Reports* reports; // the native_mdns's own, which it sets by report_to
  const char* wanted;     // the option's name
  void state_changed(vtr::mdns::state now, const char* hostname) noexcept {
    inner.state_changed(now, hostname);
    reports->mdns_state(describe(now), std::string_view(hostname),
                        std::string_view(hostname) != std::string_view(wanted));
  }
  // The whole set of addresses after a change, and what changed, before the state it
  // causes: the event log's cause line.
  void addresses_changed(const vtr::mdns::address_change& change, const char* hostname) noexcept {
    reports->mdns_addresses(change, std::string_view(hostname));
  }
};
} // namespace detail

// The responder over the native stack `st`: `Observer` is told of its state changes (the
// host's ready line), and so is `Reports` (reports.hpp: the host's event log, or nothing);
// its coroutine frames come from `Frames`. `Dual` (web::ipv6 in the set): the responder is
// the dual-stack one, on an IPv6 socket joined to ff02::fb and 224.0.0.251, answering AAAA
// for the interface's usable IPv6 addresses (net::interface_ipv6_addresses) beside A; the
// host calls address_changed when they change too. Built once and never moved (the
// responder refers to the socket and the service list, its observer to the reports).
template <class Frames, class Observer = vtr::mdns::no_observer, class Reports = no_reports,
          bool Dual = false>
class native_mdns {
public:
  static constexpr std::size_t max_services = 2; // _http._tcp, _https._tcp
  using socket_type = std::conditional_t<Dual, net::legacy::udp6_socket, net::legacy::udp_socket>;
  using observer_type = std::conditional_t<reports_anything<Reports>,
                                           detail::reported_states<Observer, Reports>, Observer>;
  using responder_type =
      vtr::mdns::responder<socket_type, exec::executor, observer_type, Frames, max_services>;

  // `st`, `ex`, `frames` and `option.name` must outlive this. Binds port 5353 on `st` and
  // joins the group (both groups when `Dual`); panics when it cannot (the host sized the
  // stack for it: a bug).
  native_mdns(net::stack& st, exec::executor& ex, const web::mdns& option, random::key seed,
              served_ports ports, Frames& frames, Observer observer = {})
      : socket_(bind_or_panic(st)),
        responder_(make_responder(st, ex, option, seed, observer, frames)) {
    if (!st.join_group(vtr::mdns::group))
      vtr::panic("web host: mDNS cannot join 224.0.0.251");
    if constexpr (Dual)
      if (!st.join_group6(vtr::mdns::group6))
        vtr::panic("web host: mDNS cannot join ff02::fb");
    std::size_t count = 0;
    services_[count++] = {option.name, "_http._tcp", ports.http, path_txt};
    if (ports.https != 0)
      services_[count++] = {option.name, "_https._tcp", ports.https, path_txt};
    if (!responder_.set_services(std::span<const vtr::mdns::service>(services_.data(), count)))
      vtr::panic("web host: the table's DNS-SD records do not fit a pool buffer");
  }
  native_mdns(const native_mdns&) = delete;
  native_mdns& operator=(const native_mdns&) = delete;

  // Where the state changes are reported from now on (the host, once its event log is
  // built, before run).
  void report_to(const Reports& reports) noexcept { reports_ = reports; }

  // Probes, announces and answers until `stop`.
  vtr::task<void> run(io::cancel_token stop) { return responder_.run(stop); }
  // The host calls these after each lease bound or given up (with `Dual`, after each change
  // of the usable IPv6 addresses too), and after each carrier change.
  void address_changed() noexcept { responder_.address_changed(); }
  void link_changed(bool up) noexcept { responder_.link_changed(up); }
  // With `Dual`: the host's IPv6 watch saw the usable addresses change.
  void ipv6_changed() noexcept
    requires Dual
  {
    responder_.address_changed();
  }
  // Closes the socket, once run has ended: a host whose stack goes before this object (the
  // twin's) calls it while the stack is there.
  void close() noexcept { socket_.close(); }

  // The label answered for now (renamed after a conflict), without ".local".
  [[nodiscard]] const char* hostname() const noexcept { return responder_.hostname(); }
  [[nodiscard]] const vtr::mdns::responder_stats& stats() const noexcept {
    return responder_.stats();
  }
  [[nodiscard]] const buffer_pool& pool() const noexcept { return pool_; }

private:
  static socket_type bind_or_panic(net::stack& st) noexcept {
    auto socket = [&] {
      if constexpr (Dual)
        return net::legacy::udp6_bind(st, vtr::mdns::port);
      else
        return net::legacy::udp_bind(st, vtr::mdns::port);
    }();
    if (!socket)
      vtr::panic("web host: mDNS cannot bind UDP port 5353");
    return std::move(*socket);
  }
  // The responder on the socket, over the stack's addresses (and IPv6 ones when `Dual`).
  responder_type make_responder(net::stack& st, exec::executor& ex, const web::mdns& option,
                                random::key seed, Observer observer, Frames& frames) noexcept {
    if constexpr (Dual)
      return responder_type(socket_, ex, pool_, &detail::stack_address,
                            vtr::mdns::ipv6_options{.addresses = &net::interface_ipv6_addresses,
                                                    .on_link = &net::interface_on_link6},
                            &st, config(option, seed), observer_of(observer, option), frames);
    else
      return responder_type(socket_, ex, pool_, &detail::stack_address, &st, config(option, seed),
                            observer_of(observer, option), frames);
  }
  observer_type observer_of(Observer observer, const web::mdns& option) const noexcept {
    if constexpr (reports_anything<Reports>)
      return {observer, &reports_, option.name};
    else {
      (void)option;
      return observer;
    }
  }
  static vtr::mdns::config config(const web::mdns& option, random::key seed) noexcept {
    vtr::mdns::config c{.seed = seed};
    c.hostname = option.name;
    c.on_link = &detail::stack_on_link;
    c.address_poll = time::duration::zero(); // the host calls address_changed
    return c;
  }

  // The TXT record of each instance: "path=/" (RFC 6763 6.3), as examples/web-app's.
  static constexpr std::byte path_txt[] = {std::byte{6},   std::byte{'p'}, std::byte{'a'},
                                           std::byte{'t'}, std::byte{'h'}, std::byte{'='},
                                           std::byte{'/'}};

  fixed_buffer_pool<2048, 16> pool_; // queries in, answers out; the largest message fits
  socket_type socket_;               // port 5353
  std::array<vtr::mdns::service, max_services> services_{};
  [[no_unique_address]] Reports reports_{}; // set by report_to; the observer points here
  responder_type responder_; // after the socket, pool, services and reports it refers to
};

} // namespace vtr::web_host
