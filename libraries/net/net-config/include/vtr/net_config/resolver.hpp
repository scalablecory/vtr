// net::resolver: names to addresses, asked of the name servers that came with the machine's
// own address (decision 0248 item 12):
//
//   net::leased_address four(machine, loop, {.seed = secrets[0]});
//   net::any_address6 six(machine, loop, {.seed = secrets[1]});
//   net::resolver names(machine, loop, {.seed = secrets[2]}, four, six);
//   const auto found = co_await names.resolve("www.example.com", dns::family::ipv4, stop);
//
// It takes one address object or several. Each lookup first compares their name servers with
// those that it has, and new ones empty its memory; it needs no task of its own. Before there
// is an address, and after it is gone, a lookup is `no_servers` at once: wait_for_address
// first.
//
// Servers are asked in the order of the address objects, three at most, a silent one last
// (dns::silent_last), and again over TCP for an answer that was cut short. With an object for
// IPv6 among them the sockets are IPv6 ones, which reach servers of both families; without,
// the program has nothing of IPv6. `localhost` is this machine, `.local` is refused with
// `local_name` (net::service_browser and mdns ask for those), and `.invalid` and `.onion` do
// not exist (dns/hosts.hpp). There is no hosts file.
#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/host_text.hpp>
#include <vtr/dns/hosts.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/dns/server_order.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/within.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/time.hpp>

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
  {
    *address.now().name_servers.begin()
  } -> std::convertible_to<typename std::remove_cvref_t<decltype(address.now())>::address_type>;
};

// `Addresses` follow from the objects that it is made with.
template <knows_name_servers... Addresses>
  requires(sizeof...(Addresses) != 0)
class resolver {
  template <class A>
  using address_of =
      typename std::remove_cvref_t<decltype(std::declval<const A&>().now())>::address_type;
  static constexpr bool dual = (std::same_as<address_of<Addresses>, io::ipv6_address> || ...);
  using sockets_type =
      std::conditional_t<dual, legacy::udp6_socket_source, legacy::udp_socket_source>;
  using streams_type =
      std::conditional_t<dual, legacy::tcp6_stream_source, legacy::tcp_stream_source>;
  using resolver_type = dns::resolver<sockets_type, exec::executor, 8, alloc::default_pool,
                                      streams_type, dns::silent_last>;

public:
  using endpoint = typename resolver_type::endpoint;

  // All of them must outlive this. Nothing goes out before a lookup.
  resolver(stack& machine, exec::executor& loop, const resolver_config& config,
           const Addresses&... addresses)
      : addresses_(&addresses...), loop_(&loop), sockets_(udp_source{&machine}),
        streams_(tcp_source{&machine}),
        resolver_(sockets_, streams_, loop, buffers_, {.seed = config.seed}) {}
  resolver(const resolver&) = delete;
  resolver& operator=(const resolver&) = delete;
  // Its lookups have ended before.
  ~resolver() { VTR_ASSERT(lookups_ == 0); }

  // The addresses of `host`, whose text is copied here. How it ended is `code`. Throws:
  // out_of_space for a frame.
  task<dns::result> resolve(std::string_view host, dns::family kind, io::cancel_token stop = {}) {
    return look_up(dns::host_text(host), dns::record_type(kind), stop);
  }
  // At most `limit` long: `timed_out` then, and `canceled` when `stop` came first. Awaited at
  // once.
  auto resolve(std::string_view host, dns::family kind, time::duration limit,
               io::cancel_token stop = {}) {
    return io::within(*loop_, limit, stop,
                      [&](io::cancel_token either) { return resolve(host, kind, either); });
  }
  // The form that dns::connector calls, with type_a or type_aaaa.
  task<dns::result> resolve(const char* host, std::uint16_t type, io::cancel_token stop) {
    return look_up(dns::host_text(host ? std::string_view(host) : std::string_view()), type, stop);
  }

  // Forgets what the servers said, and which of them were silent: for a cable that is back.
  void flush() noexcept { resolver_.flush(); }
  // Those of the last lookup; over IPv6 sockets an IPv4 one is mapped (::ffff:a.b.c.d).
  [[nodiscard]] std::span<const endpoint> servers() const noexcept {
    return std::span(servers_).first(server_count_);
  }
  [[nodiscard]] const dns::resolver_stats& stats() const noexcept { return resolver_.stats(); }

private:
  using udp_source = std::conditional_t<dual, udp6_socket_source, udp_socket_source>;
  using tcp_source = std::conditional_t<dual, tcp6_stream_source, tcp_stream_source>;
  using server_list = std::array<endpoint, resolver_type::max_servers>;

  // Counts a lookup while it is under way, whichever way it ends.
  struct counted {
    explicit counted(unsigned& lookups) noexcept : count(lookups) { ++count; }
    counted(const counted&) = delete;
    counted& operator=(const counted&) = delete;
    ~counted() { --count; }
    unsigned& count;
  };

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
    for (const auto& each : known.now().name_servers)
      if (count < to.size())
        to[count++] = server_at(each);
  }
  void take_servers() noexcept {
    server_list now{};
    std::size_t count = 0;
    std::apply([&](const auto*... each) { (add_servers(*each, now, count), ...); }, addresses_);
    if (std::ranges::equal(std::span(now).first(count), servers()))
      return; // what they said still holds
    servers_ = now;
    server_count_ = count;
    resolver_.set_servers(servers());
  }
  task<dns::result> look_up(dns::host_text host, std::uint16_t type, io::cancel_token stop) {
    const counted under_way(lookups_);
    take_servers();
    if (host.c_str() && (type == dns::type_a || type == dns::type_aaaa))
      if (const auto known = dns::known_here(
              host.c_str(), type == dns::type_a ? dns::family::ipv4 : dns::family::ipv6, {},
              loop_->now()))
        co_return *known;
    co_return co_await resolver_.resolve(host.c_str(), type, stop);
  }

  std::tuple<const Addresses*...> addresses_;
  exec::executor* loop_;
  server_list servers_{};
  std::size_t server_count_ = 0;
  unsigned lookups_ = 0; // under way
  sockets_type sockets_;
  streams_type streams_;
  paged_buffer_pool<> buffers_{2048};
  resolver_type resolver_;
};

} // namespace vtr::net
