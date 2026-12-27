// The links of a machine on which others are heard without anybody's help: what a name under
// .local and the search for services stand on (decision 0261). Not every network has it, and a
// program that does not ask for it has nothing of it:
//
//   auto around = net.neighborhood();
//   std::array<net::link_info, net::max_links> links;
//   const std::size_t count = around.links(links);
//   auto port = around.join(links[0].number);     // the two groups of multicast DNS there
//
// Most programs take `net::machine_name` (the component neighbors), which is made of it.
// vtr/net/testing/neighborhood_contract.hpp is what each of them has to pass.
#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::net {

// A program uses this many links at most.
inline constexpr std::size_t max_links = 16;

// Why there is no socket on a link, but for what the kinds of vtr/core/failure.hpp say already.
enum class neighborhood_error : std::uint8_t {
  not_allowed, // the system forbids this program the port, the groups or the list of links
};
constexpr error_list<neighborhood_error, 1> errors_of(neighborhood_error) noexcept {
  return {"neighborhood",
          {{neighborhood_error::not_allowed,
            "this system does not let the program take part in the network's names"}}};
}

// Which links count.
struct link_choice {
  // Also those that lead to no cable and no antenna: containers' bridges, tunnels, and each link
  // inside a container. The same addresses are on thousands of computers there.
  bool virtual_links = false;
  // This one alone, by the system's name for it ("eth0", "Ethernet"), whatever it is. It is read
  // while the neighborhood lives.
  const char* only = nullptr;
};

// A link that others can be on now, and this machine's addresses there.
struct link_info {
  static constexpr std::size_t max_ipv6 = 8;

  unsigned number = 0; // the system's, never 0; for as long as the link exists
  // How often the link has come back since the system started, or since the neighborhood was made:
  // another number means that the machine may be on another network, or was away from this one.
  std::uint32_t returns = 0;
  io::ipv4_address ipv4{}; // unspecified: none
  std::uint8_t ipv4_prefix = 0;
  std::uint8_t ipv6_count = 0;
  std::array<std::uint8_t, max_ipv6> ipv6_prefix{};
  std::array<io::ipv6_address, max_ipv6> ipv6{}; // usable ones, the link-local one first

  // Whether this machine has the address on this link, an IPv4 one mapped.
  [[nodiscard]] constexpr bool has(const io::ipv6_address& address) const noexcept {
    if (address.is_v4_mapped())
      return !ipv4.is_any() && address.v4() == ipv4;
    for (std::size_t i = 0; i < ipv6_count; ++i)
      if (ipv6[i] == address)
        return true;
    return false;
  }
  // Whether the address is one of this link's network, an IPv4 one mapped.
  [[nodiscard]] constexpr bool reaches(const io::ipv6_address& address) const noexcept {
    if (address.is_v4_mapped())
      return !ipv4.is_any() && address.matches(io::ipv6_address::mapped(ipv4), 96u + ipv4_prefix);
    if (address.is_link_local())
      return true;
    for (std::size_t i = 0; i < ipv6_count; ++i)
      if (address.matches(ipv6[i], ipv6_prefix[i]))
        return true;
    return false;
  }
  constexpr bool operator==(const link_info&) const = default;
};

// The name that this machine's system has for it, up to the first dot: "coffee" for
// "coffee.example.net". Empty when there is none.
class own_name {
public:
  constexpr own_name() noexcept = default;
  // One of more than 63 characters is none.
  constexpr explicit own_name(std::string_view whole) noexcept {
    const std::string_view first = whole.substr(0, whole.find('.'));
    if (first.size() < sizeof text_)
      std::copy_n(first.data(), first.size(), text_);
  }
  [[nodiscard]] constexpr const char* text() const noexcept { return text_; }
  // Whether it is `other`, without case, as names are compared (RFC 6762 16).
  [[nodiscard]] constexpr bool is(std::string_view other) const noexcept {
    const auto small = [](char c) {
      return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    };
    return !other.empty() && std::ranges::equal(std::string_view(text_), other, {}, small, small);
  }

private:
  char text_[64]{};
};

// What `net.neighborhood(choice)` gives. It belongs to the network's loop, which it does not
// outlive.
//
// - `links(out)`: writes the links that have an address now, in the system's order, and returns
//   how many there are, which may be more than `out` holds. When the system cannot say, it is
//   what it said last.
// - `changed(stop)`: until links() may say something else than at its last call, or the machine
//   has slept since the last call of links() or sleeps(). True then, false once `stop` is. One at a
//   time. A change between the two is not lost.
// - `sleeps()`: how often the machine is known to have slept since this was made. After a sleep
//   others may have its names, and its links need not have changed (RFC 6762 8). It costs little:
//   who says something on a link looks each time (vtr/net/sleep_watch.hpp).
// - `join(number)`: a socket for 224.0.0.251 and ff02::fb, port 5353, on that link alone. What it
//   sends to a group goes out there, with a TTL of 255. It hears both groups there, and unicast
//   only where the machine gives port 5353 to nobody else. Another program may have such a socket
//   too. Throws: `state_conflict` (`address_in_use`) when one keeps the port to itself,
//   `state_conflict` (`not_found`) when the link is gone, `io_failure`
//   (neighborhood_error::not_allowed) when the system forbids it, and `out_of_space` for want of
//   a descriptor or memory.
// - `ask(number)`: a socket with a port of its own, for who asks once: what it sends to a group
//   goes out on that link, and the answers come to it alone (RFC 6762 5.1, 6.7). Throws as join
//   does, but for a port that is taken.
// - `called()`: the machine's own name now. Its system may have a responder that answers for it,
//   and that would take another's word on it for a conflict.
// - `hears_itself`: whether what a socket sends to a group comes to it too, and to the other
//   programs of this machine.
template <class H>
concept neighborhood =
    io::datagram_socket<typename H::socket_type> &&
    std::same_as<typename H::socket_type::endpoint_type, io::ipv6_endpoint> &&
    requires(H& around, std::span<link_info> out, unsigned number, io::cancel_token stop) {
      { around.links(out) } noexcept -> std::same_as<std::size_t>;
      { around.changed(stop) } -> std::same_as<vtr::task<bool>>;
      { around.sleeps() } noexcept -> std::same_as<std::uint32_t>;
      { around.join(number) } -> std::same_as<typename H::socket_type>;
      { around.ask(number) } -> std::same_as<typename H::socket_type>;
      { around.called() } noexcept -> std::same_as<own_name>;
      { H::hears_itself } -> std::convertible_to<bool>;
    };

// Whether a network has one: a class that needs it says so in one line, and not in a page of
// templates.
template <class Network>
concept has_neighborhood = requires(Network& net, const link_choice& which) {
  { net.neighborhood(which) } -> neighborhood;
};
template <has_neighborhood Network>
using neighborhood_of = decltype(std::declval<Network&>().neighborhood(link_choice{}));

} // namespace vtr::net
