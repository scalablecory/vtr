// The links of this Linux system that others are on, and sockets in the group of multicast DNS
// there: what `system_network::neighborhood` gives, as vtr/net/neighborhood.hpp describes it.
//
// The links and their addresses come from rtnetlink, in calls that do not wait. A link counts as a
// real one when the system has a device for it, a network card or a virtual machine's, or when it
// stands on one that has, as a bridge or a VLAN does. What containers, tunnels and VPNs make has
// none.
//
// A socket is two, one of each family, bound to the group's address and not to the port alone. So
// port 5353 is shared with the system's own responder (avahi, systemd-resolved), and what is sent
// to this computer alone goes to that one, as if this program were not there.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/net/neighborhood.hpp>
#include <vtr/net/sleep_watch.hpp>
#include <vtr/uring/net.hpp>
#include <vtr/uring/ring.hpp>

namespace vtr::net {

namespace detail {

// Whether the link of this name leads out of the computer, by what the system tells in
// `/sys/class/net`; a test has a directory of its own.
[[nodiscard]] bool has_device(const char* link, const char* root = "/sys/class/net") noexcept;

// A wait until a descriptor can be read, and for `group_receive_ops` the datagram then.
struct readable_ops : uring::ops_base {
  using params_type = int; // the descriptor
  using result_type = io::completion<bool>;
  static io::result<bool> submit(uring::ring& on, table_type::slot& s, const int& fd) noexcept;
  static result_type finish(uring::ring& on, table_type::slot& s) noexcept;
  static result_type fail(io::error e, vtr::lease&& back) noexcept {
    return {std::unexpected(e), std::move(back)};
  }
};
struct group_receive_ops : readable_ops {
  using result_type = io::completion<io::datagram_info<io::ipv6_endpoint>>;
  static bool outcome(io::error e) noexcept { return io::is_datagram_outcome(e); }
  static result_type finish(uring::ring& on, table_type::slot& s) noexcept;
  static result_type fail(io::error e, vtr::lease&& back) noexcept {
    return {std::unexpected(e), std::move(back)};
  }
};

} // namespace detail

// An io::datagram_socket over both families, an IPv4 address mapped. One receive at a time.
class system_group_socket {
public:
  using endpoint_type = io::ipv6_endpoint;
  system_group_socket() noexcept = default;

  // A datagram that arrived damaged is an empty one from nobody.
  io::slot_awaiter<detail::group_receive_ops> receive_from(vtr::lease buffer,
                                                           io::cancel_token stop = {}) noexcept {
    return {both_.owner(), std::move(buffer), both_.fd(), stop};
  }
  // Sending never waits: the system takes the datagram now, or not (no_buffer_space).
  struct send_awaiter {
    io::completion<std::size_t> result; // every code; await_resume raises the failures
    bool await_ready() const noexcept { return true; }
    void await_suspend(std::coroutine_handle<>) const noexcept {}
    io::completion<std::size_t> await_resume() {
      return io::raise_failures(std::move(result), &io::is_datagram_outcome);
    }
  };
  send_awaiter send_to(vtr::lease buffer, const io::ipv6_endpoint& to,
                       io::cancel_token stop = {}) noexcept;
  // Its port, and no address. A socket with a port of its own has one for each family: IPv4's.
  [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept;
  void close() noexcept;

private:
  friend class system_neighborhood;
  system_group_socket(uring::ring& on, unsigned link, std::uint16_t port);
  void add(int fd, uring::fd_handle& as, uring::ring& on);

  uring::fd_handle both_; // an epoll instance that has the two below
  uring::fd_handle four_, six_;
  unsigned link_ = 0;
};
static_assert(io::datagram_socket<system_group_socket>);

// As net::neighborhood says. It does not move.
class system_neighborhood {
public:
  using socket_type = system_group_socket;
  static constexpr bool hears_itself = true;

  // Throws: `io_failure` (neighborhood_error::not_allowed) when the system does not show this
  // program its links, `out_of_space` (`no_descriptors`, `no_buffer_space`).
  // `loop` is the one that `on` serves.
  system_neighborhood(uring::ring& on, exec::executor& loop, const link_choice& which);
  system_neighborhood(const system_neighborhood&) = delete;
  system_neighborhood& operator=(const system_neighborhood&) = delete;

  [[nodiscard]] std::size_t links(std::span<link_info> out) noexcept;
  task<bool> changed(io::cancel_token stop);
  [[nodiscard]] std::uint32_t sleeps() noexcept;
  [[nodiscard]] system_group_socket join(unsigned number);
  [[nodiscard]] system_group_socket ask(unsigned number);
  [[nodiscard]] own_name called() const noexcept; // gethostname(2)

private:
  // Reads all that there is from `news_`; whether there was something.
  bool empty_news() noexcept;
  bool look() noexcept; // into last_ and count_; false leaves them as they were

  uring::ring* ring_;
  exec::executor* loop_;
  link_choice which_;
  sleep_watch watch_;
  std::uint32_t sleeps_ = 0;   // at the last call of links() or sleeps()
  uring::fd_handle questions_; // a socket to rtnetlink
  uring::fd_handle news_;      // another, which hears of each change of a link or an address
  std::uint32_t asked_ = 0;    // the number of the last question
  std::array<link_info, max_links> last_{};
  std::size_t count_ = 0; // of the links that there are; those past max_links are not in last_
};
static_assert(neighborhood<system_neighborhood>);

} // namespace vtr::net
