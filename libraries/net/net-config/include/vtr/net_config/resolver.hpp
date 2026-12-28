// net::resolver: names to addresses, asked of the name servers that came with the machine's
// own address (decision 0248 item 12):
//
//   net::leased_address four(machine, loop, {.seed = secrets[0]});
//   net::any_address6 six(machine, loop, {.seed = secrets[1]});
//   net::resolver names(machine, loop, {.seed = secrets[2]}, four, six);
//   const auto found = co_await names.resolve("www.example.com", dns::family::ipv4, stop);
//
// It takes one address object or several. Each lookup first compares their name servers with those
// that it has, and new ones empty its memory; it needs no task of its own. It looks again before
// each question: servers that come while the first are silent are asked next. Before there is an
// address, and after it is gone, a lookup is `no_servers` at once: wait_for_address first.
//
// Servers are asked in the order of the address objects, three at most, a silent one last
// (dns::silent_last), and again over TCP for an answer that was cut short. With an object for
// IPv6 among them the sockets are IPv6 ones, which reach servers of both families; without,
// the program has nothing of IPv6. `localhost` is this machine, `.local` is refused with
// `local_name` (net::service_browser and mdns ask for those), and `.invalid` and `.onion` do
// not exist (dns/hosts.hpp). There is no hosts file, and a short name is not completed.
#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/dns/host_text.hpp>
#include <vtr/dns/machine_resolver.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/random/siphash.hpp>

namespace vtr::net {

// What a resolver is made with.
struct resolver_config {
  random::key seed; // of the questions' numbers: from the platform's source of entropy
  // As the other configs of net-config have it; any seed will do.
  [[nodiscard]] constexpr bool valid() const noexcept { return true; }
};

// leased_address, any_address and any_address6 are such: they know of name servers.
template <class A>
concept knows_name_servers = requires(const A& address) {
  address.now().name_servers.begin();
  address.now().address.is_any();
  {
    *address.now().name_servers.begin()
  } -> std::convertible_to<typename std::remove_cvref_t<decltype(address.now())>::address_type>;
};

namespace detail {
template <class A>
using address_of =
    typename std::remove_cvref_t<decltype(std::declval<const A&>().now())>::address_type;

// The sockets of a resolver: `Dual` ones reach servers of both families.
template <bool Dual>
struct resolver_sockets {
  using udp = std::conditional_t<Dual, udp6_socket_source, udp_socket_source>;
  using tcp = std::conditional_t<Dual, tcp6_stream_source, tcp_stream_source>;
  using sockets = std::conditional_t<Dual, legacy::udp6_socket_source, legacy::udp_socket_source>;
  using streams = std::conditional_t<Dual, legacy::tcp6_stream_source, legacy::tcp_stream_source>;
  using resolver =
      dns::machine_resolver<sockets, streams, exec::executor, dns::silent_last_renewed>;
};
// Whether `state`, which tells of `server`, has an address to ask it from. A router tells of its
// name servers a second or two before the machine has an IPv6 address; until then only one on the
// cable itself could answer.
template <class State, class Address>
[[nodiscard]] constexpr bool can_ask(const State& state, const Address& server) noexcept {
  if constexpr (std::same_as<Address, io::ipv6_address>)
    return !state.address.is_any() || server.is_link_local();
  else
    return true;
}
// How many of a stack's UDP sockets a resolver takes before its questions share them: all but the
// 4 that a machine needs for itself (machine_config), and one at least.
[[nodiscard]] constexpr std::size_t ports_for_names(std::size_t udp_sockets) noexcept {
  constexpr std::size_t others = 4;
  return udp_sockets > others ? udp_sockets - others : 1;
}
template <class... Addresses>
inline constexpr bool any_ipv6 = (std::same_as<address_of<Addresses>, io::ipv6_address> || ...);
} // namespace detail

// `Addresses` follow from the objects that it is made with. Its calls are those of
// dns::machine_resolver: `resolve`, which gives a dns::result, `flush`, `servers`, those of the
// last lookup, where over IPv6 sockets an IPv4 one is mapped (::ffff:a.b.c.d), and `stats`.
template <knows_name_servers... Addresses>
  requires(sizeof...(Addresses) != 0)
class resolver : public detail::resolver_sockets<detail::any_ipv6<Addresses...>>::resolver {
  static constexpr bool dual = detail::any_ipv6<Addresses...>;
  using parts = detail::resolver_sockets<dual>;
  using base = typename parts::resolver;
  friend base;

public:
  using endpoint = typename base::endpoint;

  // All of them must outlive this. Nothing goes out before a lookup.
  resolver(stack& machine, exec::executor& loop, const resolver_config& config,
           const Addresses&... addresses)
      : base(loop, typename parts::sockets(typename parts::udp{&machine}),
             typename parts::streams(typename parts::tcp{&machine}), config.seed, 2048,
             detail::ports_for_names(machine.limits().udp_sockets)),
        addresses_(&addresses...) {
    this->look_before_each(
        [](void* self) noexcept { static_cast<resolver*>(self)->look_at_addresses(); }, this);
  }

protected: // for net::machine's, which waits for an address before it asks
  using server_list = typename base::server_list;

  static endpoint server_at(io::ipv4_address address) noexcept {
    if constexpr (dual)
      return {io::ipv6_address::mapped(address), dns::server_port};
    else
      return {address, dns::server_port};
  }
  static endpoint server_at(const io::ipv6_address& address) noexcept
    requires dual
  {
    return {address, dns::server_port};
  }
  static void add_servers(const auto& known, server_list& to, std::size_t& count) noexcept {
    const auto state = known.now();
    for (const auto& each : state.name_servers)
      if (count < to.size() && detail::can_ask(state, each))
        to[count++] = server_at(each);
  }
  void look_at_addresses() noexcept {
    server_list now{};
    std::size_t count = 0;
    std::apply([&](const auto*... each) { (add_servers(*each, now, count), ...); }, addresses_);
    this->take_servers(std::span<const endpoint>(now).first(count));
  }
  task<dns::result> look_up(dns::host_text host, std::uint16_t type, io::cancel_token stop) {
    const typename base::counted under_way(*this);
    look_at_addresses();
    if (const auto known = this->known(host, type, {}))
      co_return *known;
    co_return co_await this->ask(host, type, stop);
  }

private:
  std::tuple<const Addresses*...> addresses_;
};

} // namespace vtr::net
