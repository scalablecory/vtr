// The stack's UDP sockets: `udp_socket` (IPv4) and `udp6_socket` (dual-stack, decision 0043),
// io::datagram_socket handles to a slot of a net::stack (stack.hpp, which includes this and
// opens them: stack::udp_bind, udp6_bind, udp_connect). Their values and throws are
// concepts.hpp's datagram_socket's (README, Errors); their bodies are in src/stack_udp.cpp.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vtr/allocators/pages.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/net/detail/stack_waits.hpp>
#include <vtr/net/stack_reports.hpp>

namespace vtr::net {

class stack;

// An IPv4 UDP socket bound to a port of the stack, or connected to a peer.
class udp_socket {
public:
  using endpoint_type = io::ipv4_endpoint;
  udp_socket() noexcept = default;
  udp_socket(udp_socket&& o) noexcept : s_(std::exchange(o.s_, nullptr)), id_(o.id_) {}
  udp_socket& operator=(udp_socket&& o) noexcept {
    if (this != &o) {
      close();
      s_ = std::exchange(o.s_, nullptr);
      id_ = o.id_;
    }
    return *this;
  }
  ~udp_socket() { close(); }

  class receive_awaiter {
  public:
    receive_awaiter(stack* s, detail::handle_id id, vtr::lease l, io::cancel_token t) noexcept
        : s_(s), id_(id), l_(std::move(l)), t_(t) {}
    receive_awaiter(const receive_awaiter&) = delete;
    ~receive_awaiter();
    bool await_ready() noexcept;
    bool await_suspend(std::coroutine_handle<> h) noexcept;
    io::completion<io::datagram_info<>> await_resume();

  private:
    stack* s_;
    detail::handle_id id_;
    vtr::lease l_;
    io::cancel_token t_;
    wait_node w_{};
  };
  // Sending never waits. The datagram is with the card when this ends, or it is for a neighbor
  // whose address is being asked for, and then it waits for that, unless newer ones take its place.
  // `no_buffer_space`, with the buffer given back: no frame was free for it, the card had no place,
  // or its fragments found too few places to wait in. None of it has left then, but for a datagram
  // in fragments when the frames ran out between two, or the card refused one without having said
  // before that it has no room. `host_unreachable`, with the buffer too: so many neighbors are
  // being asked for that this one can't be (a datagram to another may go).
  struct send_awaiter {
    io::completion<std::size_t> result; // every code; await_resume raises the failures
    bool await_ready() const noexcept { return true; }
    void await_suspend(std::coroutine_handle<>) const noexcept {}
    io::completion<std::size_t> await_resume() {
      return io::raise_failures(std::move(result), &io::is_datagram_outcome);
    }
  };

  receive_awaiter receive_from(vtr::lease l, io::cancel_token t = {}) noexcept {
    return {s_, id_, std::move(l), t};
  }
  send_awaiter send_to(vtr::lease l, io::ipv4_endpoint to, io::cancel_token t = {}) noexcept;
  // Whether the card has a place for a datagram now, as far as it can tell, asked before one is
  // made: for who notes it as sent when it is made (QUIC's driver). Nobody is told when a place is
  // free again. True on a closed socket: the send says so.
  [[nodiscard]] bool room_to_send() const noexcept;
  // send_to with the IP source `source` in place of the interface's address: the
  // interface's own, or the unspecified address (0.0.0.0) to the limited broadcast address,
  // as a host that has no address of its own sends while it starts (RFC 1122 3.2.1.3; a
  // DHCP client's messages with ciaddr 0, RFC 2131 4.1, whatever the interface holds, a
  // link-local address included). Any other source, or 0.0.0.0 to any other destination,
  // is invalid_argument (`invalid_argument`) and sends nothing. A program that never calls
  // it links none of it.
  send_awaiter send_from(vtr::lease buffer, io::ipv4_address source, io::ipv4_endpoint to,
                         io::cancel_token token = {}) noexcept;
  [[nodiscard]] io::ipv4_endpoint local_endpoint() const noexcept;
  // A datagram larger than the path MTU (the interface MTU for broadcast and multicast)
  // goes in fragments with DF clear, up to the IPv4 limit (65507 bytes of data); one that
  // fits goes whole with DF set (path MTU discovery, RFC 1191). With `on`, a larger one is
  // refused with invalid_argument (message_too_long) instead (the application sizes its
  // datagrams by `take_error()`'s MTU).
  void set_dont_fragment(bool on) noexcept;
  // The peer of a socket from `stack::udp_connect`; any() for one from `udp_bind`.
  [[nodiscard]] io::ipv4_endpoint remote_endpoint() const noexcept;
  // The last ICMP error reported for a datagram this socket sent, if any; clears it. A
  // connected socket also reports a port or protocol unreachable from its peer once, as
  // connection_refused on its next receive or send (which then sends nothing), as a
  // connected kernel socket does; this record is kept apart.
  std::optional<udp_error> take_error() noexcept;
  // IP TTL of what this socket sends (1 to 255), unicast and multicast alike; 0 goes back
  // to the defaults (stack_config::ttl for unicast and broadcast, 1 for multicast).
  void set_ttl(std::uint8_t ttl) noexcept;
  // How many datagrams wait here for receive_from while the program is busy; what comes beyond is
  // dropped (stack_stats::udp_queue_drops). A new socket holds 8, enough for one that talks to a
  // few servers. One that serves many clients asks for as many as may come at once. Those past the
  // eighth are copied into blocks of 32 KiB from `source`, taken as they come and given back as
  // they are read. A block is taken only when `source` still has room for others besides: 64 KiB in
  // runs of each size from a page to 64 KiB, so some 350 KiB in all. With less memory they are
  // dropped, so a flood at any number of sockets leaves room for the network card's frames and a
  // few connections (a request for more than 64 KiB is not looked after; a stack's first connection
  // needs a run of 64 KiB, and its 33rd). It stays so after the flood, too: blocks that were given
  // back serve only runs of their size until a chunk of the page heap, 2 MiB, is wholly free. A
  // later call changes `most`. False, and all as before, without memory for the queue itself (a
  // page), or on a closed socket. `source` outlives the socket.
  template <alloc::allocator A = alloc::pages>
  [[nodiscard]] bool hold_datagrams(std::size_t most, A source = A{}) noexcept;
  void close() noexcept;

private:
  friend class stack;
  friend class udp6_socket;
  udp_socket(stack* s, detail::handle_id id) noexcept : s_(s), id_(id) {}
  // send_to's and send_from's one body (src/stack_udp.cpp), from the IP source `source`,
  // which the caller has chosen: send_to the interface's address, send_from the one it
  // was given and checked.
  send_awaiter send_as(vtr::lease& buffer, io::ipv4_endpoint to, io::ipv4_address source) noexcept;
  stack* s_ = nullptr;
  detail::handle_id id_{};
};
static_assert(io::datagram_socket<udp_socket>);

// A dual-stack UDP socket (decision 0043; `stack::udp6_bind`): IPv6 datagrams and IPv4 ones
// on its port, the IPv4 ones reported with mapped addresses (::ffff:a.b.c.d). Sending to a
// mapped address goes over IPv4. Binding a port takes it from both families: a udp_socket
// and a udp6_socket cannot share one. An IPv6 datagram larger than the path MTU goes in
// fragments (RFC 8200 4.5).
class udp6_socket {
public:
  using endpoint_type = io::ipv6_endpoint;
  udp6_socket() noexcept = default;

  class receive_awaiter {
  public:
    receive_awaiter(stack* s, detail::handle_id id, vtr::lease l, io::cancel_token t) noexcept
        : s_(s), id_(id), l_(std::move(l)), t_(t) {}
    receive_awaiter(const receive_awaiter&) = delete;
    ~receive_awaiter();
    bool await_ready() noexcept;
    bool await_suspend(std::coroutine_handle<> h) noexcept;
    io::completion<io::datagram_info<io::ipv6_endpoint>> await_resume();

  private:
    stack* s_;
    detail::handle_id id_;
    vtr::lease l_;
    io::cancel_token t_;
    wait_node w_{};
  };
  receive_awaiter receive_from(vtr::lease l, io::cancel_token t = {}) noexcept {
    return {v4_.s_, v4_.id_, std::move(l), t};
  }
  udp_socket::send_awaiter send_to(vtr::lease l, io::ipv6_endpoint to,
                                   io::cancel_token t = {}) noexcept;
  // As udp_socket's.
  [[nodiscard]] bool room_to_send() const noexcept { return v4_.room_to_send(); }
  // The unspecified address (the socket takes every address of the interface) and the port.
  [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept;
  // Hop limit (IPv6) and TTL (IPv4) of what it sends; 0: the defaults (the router's hop
  // limit, 1 for multicast).
  void set_hop_limit(std::uint8_t hops) noexcept { v4_.set_ttl(hops); }
  // On: a datagram larger than the path MTU is refused (invalid_argument, message_too_long)
  // rather than sent in fragments (IPV6_DONTFRAG; DF over IPv4).
  void set_dont_fragment(bool on) noexcept { v4_.set_dont_fragment(on); }
  // The last ICMP error about a datagram this socket sent, once (as udp_socket::take_error).
  std::optional<udp6_error> take_error() noexcept;
  // As udp_socket::hold_datagrams.
  template <alloc::allocator A = alloc::pages>
  [[nodiscard]] bool hold_datagrams(std::size_t most, A source = A{}) noexcept {
    return v4_.hold_datagrams(most, source);
  }
  void close() noexcept { v4_.close(); }
  [[nodiscard]] bool valid() const noexcept { return v4_.s_ != nullptr; }

private:
  friend class stack;
  explicit udp6_socket(udp_socket s) noexcept : v4_(std::move(s)) {}
  udp_socket v4_;
};
static_assert(io::datagram_socket<udp6_socket>);

} // namespace vtr::net
