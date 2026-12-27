// The links of this Windows system that others are on, and sockets in the group of multicast DNS
// there: what `system_network::neighborhood` gives, as vtr/net/neighborhood.hpp describes it.
//
// The links and their addresses come from the IP Helper API. A link counts as a real one when
// Windows says that it is hardware, or when it is an Ethernet or a wireless one that packets to
// the Internet leave by: on a computer whose card belongs to a switch of Hyper-V, Windows' own
// address is on a virtual adapter. A VPN that makes itself look like an Ethernet card and takes
// all traffic passes too; `link_choice::only` names one link.
//
// A socket is bound to the port of every address, for Windows binds none to a group's. It shares
// port 5353 with Windows' own responder and with browsers, and hears the group on its link alone.
// What is sent to this computer alone goes to one of those who share the port, and Windows does
// not say to which.
//
// The link of this computer to itself ("Loopback Pseudo-Interface 1"), if `only` names it, has
// IPv4 alone, and its sockets are bound to its address: nobody else reaches them, and Windows'
// firewall asks nobody.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/iocp/doorbell.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/iocp/port.hpp>
#include <vtr/iphelper/network.hpp>
#include <vtr/net/neighborhood.hpp>
#include <vtr/net/sleep_watch.hpp>

namespace vtr::net {

namespace detail {

// Has a bound socket send a family's datagrams on the link alone, with a TTL of 255 (RFC 6762 11),
// and hear that family's group of multicast DNS there if `joins`. 0, or Windows' error.
[[nodiscard]] int use_ipv4(iocp::native_socket socket, unsigned link, bool joins) noexcept;
[[nodiscard]] int use_ipv6(iocp::native_socket socket, unsigned link, bool joins) noexcept;

// A datagram's send. Where the link has no address of the family, or has just lost it, Windows
// says that the address is not to be had, which is no failure of the socket.
struct group_send_ops : iocp::send_message_ops {
  static bool outcome(io::error code) noexcept { return io::is_datagram_outcome(code); }
  static result_type finish(iocp::port& on, iocp::op_slot& slot) noexcept {
    result_type done = iocp::send_message_ops::finish(on, slot);
    if (!done.status && done.status.error() == io::error::address_unavailable)
      done.status = std::unexpected(io::error::network_unreachable);
    return done;
  }
};

} // namespace detail

// An io::datagram_socket over both families, an IPv4 address mapped. One receive at a time. It
// sends on its link alone, each datagram with a TTL of 255.
class system_group_socket {
public:
  using endpoint_type = io::ipv6_endpoint;
  system_group_socket() noexcept = default;

  auto receive_from(vtr::lease buffer, io::cancel_token stop = {}) noexcept {
    return socket_.receive_from(std::move(buffer), stop);
  }
  io::slot_awaiter<detail::group_send_ops> send_to(vtr::lease buffer, const io::ipv6_endpoint& to,
                                                   io::cancel_token stop = {}) noexcept {
    iocp::socket_handle& handle = socket_.handle();
    return {handle.owner(), std::move(buffer), {&handle, iocp::to_native(to)}, stop};
  }
  [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept {
    return socket_.local_endpoint();
  }
  void close() noexcept { socket_.close(); }
  [[nodiscard]] iocp::native_socket socket() const noexcept { return socket_.socket(); }

private:
  friend class system_neighborhood;
  explicit system_group_socket(iocp::udp6_socket&& socket) noexcept : socket_(std::move(socket)) {}
  iocp::udp6_socket socket_;
};
static_assert(io::datagram_socket<system_group_socket>);

// As net::neighborhood says. It does not move.
class system_neighborhood {
public:
  using socket_type = system_group_socket;
  static constexpr bool hears_itself = true;

  // Throws: `io_failure` when Windows does not tell of changes, `out_of_space`, std::bad_alloc.
  // `loop` is the one that `on` serves.
  system_neighborhood(iocp::port& on, exec::executor& loop, const link_choice& which);
  system_neighborhood(const system_neighborhood&) = delete;
  system_neighborhood& operator=(const system_neighborhood&) = delete;

  [[nodiscard]] std::size_t links(std::span<link_info> out) noexcept;
  task<bool> changed(io::cancel_token stop);
  [[nodiscard]] std::uint32_t sleeps() noexcept;
  [[nodiscard]] system_group_socket join(unsigned number);
  [[nodiscard]] system_group_socket ask(unsigned number);
  [[nodiscard]] own_name called() const noexcept; // the DNS host name

private:
  // The links with an address, and how many: those past max_links are only counted.
  struct seen {
    std::array<link_info, max_links> links{};
    std::size_t count = 0;
    bool operator==(const seen&) const = default;
  };
  // Leaves `out` as it was when Windows does not say.
  void look(seen& out) const noexcept;

  iocp::port* port_;
  exec::executor* loop_;
  link_choice which_;
  sleep_watch asleep_;
  std::uint32_t sleeps_ = 0; // at the last call of links() or sleeps()
  seen last_;                // what links() said last
  iocp::doorbell bell_;
  iphelper::change_watch watch_; // rings it, so it goes first
};
static_assert(neighborhood<system_neighborhood>);

} // namespace vtr::net
