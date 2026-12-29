// What dns::over_tls is made of (vtr/dns/over_tls.hpp): its servers, how a connection to one is
// opened, and the resolver over them.
#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/host_text.hpp>
#include <vtr/dns/hosts.hpp>
#include <vtr/dns/kept_connections.hpp>
#include <vtr/dns/machine_resolver.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/dns/privacy_error.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/dns/server_order.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/network.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/tls/connect.hpp>

namespace vtr::dns {

// A private name server: where it is, and who it has to prove to be.
struct tls_server {
  // An IPv4 or IPv6 address as text. It has no name to look up: that would be asked in the clear.
  std::string_view address;
  // The name that its certificate is for, as its owner gives it beside the address.
  std::string_view name = {};
  // For a server that made its own certificate: that one, or its SHA-256 fingerprint as text, is
  // accepted, and no other. Its `name` and the authorities then do not count, its dates do. This
  // is not the pinned profile of RFC 7858 4.2, which knows a server by its key: when the
  // certificate is renewed it is another one, and has to be given anew.
  tls::exact_certificate exactly = {};
  std::uint16_t port = 853;
};

// What a certificate is checked with, when the network below does not know it.
struct over_tls_options {
  tls::trust authorities = {}; // whom to believe; without it, whom the system trusts
  tls::time_source clock = {}; // any object with `unix_ms()`; without it, the system's
};

namespace detail {

// A server as over_tls keeps it.
struct known_server {
  io::ipv6_endpoint at{};
  host_text name;
  tls::exact_certificate exactly;
};

// Throws: invalid_argument (server_list_error).
inline known_server checked_server(const tls_server& given) {
  known_server out;
  io::ipv6_address where;
  if (const auto four = io::parse_ipv4(given.address))
    where = io::ipv6_address::mapped(*four);
  else if (const auto six = io::parse_ipv6(given.address))
    where = *six;
  if (where == io::ipv6_address{} || where == io::ipv6_address::mapped(io::ipv4_address{}))
    raise<invalid_argument>(server_list_error::bad_address);
  if (given.port == 0 || given.port == 53) // RFC 7858 3.1: "MUST NOT"
    raise<invalid_argument>(server_list_error::port_53);
  out.at = {where, given.port};
  out.exactly = given.exactly;
  const bool by_itself = given.name.empty() && given.exactly.given();
  out.name = host_text(by_itself ? given.address : given.name);
  name as_name;
  if (!out.name.c_str() || !as_name.assign(out.name.c_str()))
    raise<invalid_argument>(server_list_error::bad_name);
  return out;
}

// The servers, and how a connection to one is opened.
template <net::network Plain>
class server_book {
public:
  static constexpr std::size_t most = 3;

  // Throws: as over_tls.
  server_book(Plain& plain, std::span<const tls_server> given, const over_tls_options& how)
      : plain_(&plain), how_(how), numbers_(random::make_key(plain.entropy())) {
    if (given.empty() || given.size() > most)
      raise<invalid_argument>(server_list_error::how_many);
    bool by_authority = false;
    for (const tls_server& each : given) {
      const known_server now = checked_server(each);
      for (const known_server& other : servers())
        if (other.at == now.at)
          raise<invalid_argument>(server_list_error::twice);
      by_authority = by_authority || !now.exactly.given();
      servers_[count_++] = now;
    }
    if (!tls::knows_authorities<Plain> && by_authority && !how_.authorities.given())
      raise<state_conflict>(tls::connect_error::no_authorities);
    if (!tls::knows_time<Plain> && !how_.clock.given())
      raise<state_conflict>(tls::connect_error::no_clock);
  }

  [[nodiscard]] std::span<const known_server> servers() const noexcept {
    return std::span(servers_).first(count_);
  }
  [[nodiscard]] Plain& plain() const noexcept { return *plain_; }
  // A clock that shows less than 2025-01-01 was never set, and no certificate can be checked. The
  // same bound as `before_vtr` in tls-connect's detail/secure_block.hpp, which refuses the
  // certificate: change both. It is asked for here so that a lookup fails before anything is sent,
  // and is not remembered as failed when the clock is right a moment later.
  [[nodiscard]] bool clock_is_set() const noexcept {
    constexpr std::uint64_t before_vtr_ms = 1'735'689'600'000;
    if (how_.clock.given())
      return how_.clock.given()->unix_ms() >= before_vtr_ms;
    if constexpr (tls::knows_time<Plain>)
      return plain_->wall_clock().unix_ms() >= before_vtr_ms;
    else
      return false; // refused by the constructor
  }

  // The stream_opener of the kept connections.
  struct opener {
    using endpoint_type = io::ipv6_endpoint;
    using stream_type = tls::secure_stream<typename Plain::stream_type>;
    server_book* book;
    task<stream_type> operator()(const io::ipv6_endpoint& to) { return open(*book, to); }
    random::generator& random() noexcept { return book->numbers_; }
  };

private:
  static task<typename opener::stream_type> open(server_book& self, io::ipv6_endpoint to) {
    const known_server& there = *std::ranges::find(self.servers(), to, &known_server::at);
    auto below = co_await self.plain_->connect(to, io::cancel_token{});
    if (!below)
      raise<out_of_space>();
    co_return co_await tls::over(
        *self.plain_, std::move(*below), there.name.view(),
        {.authorities = self.how_.authorities, .exactly = there.exactly, .clock = self.how_.clock});
  }

  Plain* plain_;
  over_tls_options how_;
  random::generator numbers_;
  std::array<known_server, most> servers_{};
  std::size_t count_ = 0;
};

// A resolver of a system, which knows this machine's hosts file (searching_resolver).
template <class Names>
concept knows_hosts = requires(Names& names, const host_text& host) {
  { names.known_here(host, type_a) } -> std::same_as<std::optional<result>>;
};

// The hosts file as `plain` follows it, or nothing.
template <class Plain, bool = knows_hosts<typename Plain::resolver_type>>
struct hosts_of {
  explicit hosts_of(Plain& /*plain*/) noexcept {}
  static std::optional<result> find(const host_text& /*host*/, std::uint16_t /*type*/) noexcept {
    return std::nullopt;
  }
};
template <class Plain>
struct hosts_of<Plain, true> {
  explicit hosts_of(Plain& plain) : names(plain.resolver()) {}
  std::optional<result> find(const host_text& host, std::uint16_t type) {
    return names.known_here(host, type);
  }
  typename Plain::resolver_type names; // asked for nothing else
};

template <class Plain>
using private_ports = kept_connections<typename server_book<Plain>::opener>;

// The resolver, over the kept connections. The book comes first: the connections use it.
template <net::network Plain>
class private_names : private server_book<Plain>,
                      public machine_resolver<typename server_book<Plain>::opener, no_streams,
                                              exec::executor, silent_last, private_ports<Plain>> {
  using book = server_book<Plain>;
  using base = machine_resolver<typename book::opener, no_streams, exec::executor, silent_last,
                                private_ports<Plain>>;
  template <class, class, io::timer_service, class, class>
  friend class vtr::dns::machine_resolver;

public:
  private_names(Plain& plain, std::span<const tls_server> given, const over_tls_options& how)
      : book(plain, given, how),
        base(plain.loop(), typename book::opener{this}, random::make_key(plain.entropy())),
        hosts_(plain) {
    std::array<io::ipv6_endpoint, book::most> at{};
    std::ranges::transform(book::servers(), at.begin(), &known_server::at);
    this->take_servers(std::span<const io::ipv6_endpoint>(at).first(book::servers().size()));
  }

  void start_anew() noexcept {
    this->flush();
    this->ports().forget();
    in_vain_ = false;
  }

  // Why no server can be asked; null when one can.
  [[nodiscard]] std::optional<privacy_error> reason() const noexcept {
    if (!book::clock_is_set())
      return privacy_error::clock_not_set;
    if (const unreachable* const why = this->ports().trouble())
      return reason_of(*why);
    return in_vain_ ? std::optional(privacy_error::nobody_answers) : std::nullopt;
  }
  [[nodiscard]] std::string_view why() const noexcept {
    const auto found = reason();
    return found ? core_detail::listed_text<privacy_error>(static_cast<std::uint16_t>(*found))
                 : std::string_view();
  }
  void raise_why() const {
    if (const auto found = reason())
      raise_privacy_error(*found);
  }

private:
  vtr::task<result> look_up(host_text host, std::uint16_t type, io::cancel_token stop) {
    const typename base::counted under_way(*this);
    if (auto here = hosts_.find(host, type))
      co_return *here;
    if (auto here = this->known(host, type, std::string_view()))
      co_return *here;
    if (!book::clock_is_set() && !is_address(host.view())) {
      result unasked;
      unasked.type = type;
      unasked.code = status::server_failure;
      co_return unasked;
    }
    // A machine that has just been switched on may wait longer for its address than a lookup does
    // for an answer.
    if constexpr (requires { book::plain().wait_for_way(base::servers(), stop); }) {
      if (!is_address(host.view()))
        co_await book::plain().wait_for_way(base::servers(), stop);
    }
    const result found = co_await this->ask(host, type, stop);
    if (found.code != status::canceled)
      in_vain_ = found.code == status::timed_out;
    co_return found;
  }
  static bool is_address(std::string_view text) noexcept {
    return io::parse_ipv4(text) || io::parse_ipv6(text);
  }

  [[no_unique_address]] hosts_of<Plain> hosts_;
  // The last lookup that ended had no answer in time. A resolver gives up a moment before a
  // connection does that took the question, and only the connection's end gives a reason.
  bool in_vain_ = false;
};

} // namespace detail
} // namespace vtr::dns
