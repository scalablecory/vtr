// The links of the made-up machine, and what a program does on them that wants to be found by its
// neighbors: the neighborhood (vtr/net/neighborhood.hpp) of a made_up_network
// (made_up_network.hpp beside this, which gives it). made_up_neighbor.hpp has the other machines.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/net/neighborhood.hpp>
#include <vtr/net/sleep_watch.hpp>
#include <vtr/sim/backend.hpp>

namespace vtr::net::testing {

// What the machine can be on. It starts on the cable alone, as 192.0.2.2; on the wireless it is
// 198.51.100.2. Its IPv6 addresses there are link-local ones.
enum class made_up_link : std::uint8_t { cable, wireless };

// How badly a link carries what is sent to a group, to each machine by itself. In a hundred.
struct made_up_radio {
  unsigned lost = 0;
  unsigned twice = 0; // of what arrives; the second one a little later
};

namespace detail {

struct network_state;
struct group_port; // a socket on a link, this machine's or a neighbor's

// The slot_awaiter policies of its operations. A send ends at once.
struct group_receive_ops {
  using backend_type = sim::io_backend;
  using table_type = sim::io_backend::table_type;
  using params_type = group_port*;
  using result_type = io::completion<io::datagram_info<io::ipv6_endpoint>>;
  static table_type& table(backend_type& b) noexcept { return b.table(); }
  static io::result<bool> submit(backend_type& b, table_type::slot& s, group_port* const& at);
  static void cancel(backend_type& b, table_type::slot& s);
  static result_type finish(backend_type& b, table_type::slot& s);
  static result_type fail(io::error why, vtr::lease&& buffer) {
    return {std::unexpected(why), std::move(buffer)};
  }
  static bool outcome(io::error code) noexcept { return io::is_datagram_outcome(code); }
};
struct group_send_ops {
  using backend_type = sim::io_backend;
  using table_type = sim::io_backend::table_type;
  using params_type = std::pair<group_port*, io::ipv6_endpoint>;
  using result_type = io::completion<std::size_t>;
  static table_type& table(backend_type& b) noexcept { return b.table(); }
  static io::result<bool> submit(backend_type& b, table_type::slot& s, const params_type& to);
  static void cancel(backend_type&, table_type::slot&) {}
  static result_type finish(backend_type& b, table_type::slot& s);
  static result_type fail(io::error why, vtr::lease&& buffer) {
    return {std::unexpected(why), std::move(buffer)};
  }
  static bool outcome(io::error code) noexcept { return io::is_datagram_outcome(code); }
};

void close_group_port(group_port*& at) noexcept;
io::ipv6_endpoint place_of(const group_port* at) noexcept;

} // namespace detail

// A socket that neighborhood's join() and ask() give. What it sends to a group reaches every
// socket for the groups on that link, its own too if it is one; what it sends to a machine's port
// 5353 reaches the last of those that share it there, as on Linux.
class made_up_group_socket {
public:
  using endpoint_type = io::ipv6_endpoint;
  made_up_group_socket() noexcept = default;
  made_up_group_socket(sim::io_backend& backend, detail::group_port* at) noexcept
      : backend_(&backend), port_(at) {}
  made_up_group_socket(made_up_group_socket&& other) noexcept
      : backend_(other.backend_), port_(std::exchange(other.port_, nullptr)) {}
  made_up_group_socket& operator=(made_up_group_socket&& other) noexcept {
    if (this != &other) {
      close();
      backend_ = other.backend_;
      port_ = std::exchange(other.port_, nullptr);
    }
    return *this;
  }
  ~made_up_group_socket() { close(); }

  // As every io::datagram_socket.
  io::slot_awaiter<detail::group_receive_ops> receive_from(vtr::lease room,
                                                           io::cancel_token stop = {}) {
    return {*backend_, std::move(room), port_, stop};
  }
  io::slot_awaiter<detail::group_send_ops> send_to(vtr::lease data, const io::ipv6_endpoint& to,
                                                   io::cancel_token stop = {}) {
    return {*backend_, std::move(data), {port_, to}, stop};
  }
  [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept {
    return detail::place_of(port_);
  }
  void close() noexcept { detail::close_group_port(port_); }

private:
  sim::io_backend* backend_ = nullptr;
  detail::group_port* port_ = nullptr; // the backend's; null once closed
};

// What made_up_network::neighborhood gives. No link of it is a virtual one; the names that
// link_choice::only can say are "cable" and "wireless".
class made_up_neighborhood {
public:
  using socket_type = made_up_group_socket;
  static constexpr bool hears_itself = true;

  made_up_neighborhood(detail::network_state& net, const link_choice& which) noexcept;

  // As net::neighborhood says.
  [[nodiscard]] std::size_t links(std::span<link_info> out) noexcept;
  task<bool> changed(io::cancel_token stop);
  [[nodiscard]] std::uint32_t sleeps() noexcept;
  [[nodiscard]] made_up_group_socket join(unsigned number);
  [[nodiscard]] made_up_group_socket ask(unsigned number);
  [[nodiscard]] own_name called() const noexcept;

private:
  detail::network_state* net_;
  link_choice which_;
  std::uint64_t seen_ = 0; // the network's count of changes when links() looked
  sleep_watch watch_;
  std::uint32_t sleeps_ = 0; // at the last call of links() or sleeps()
};
static_assert(neighborhood<made_up_neighborhood>);

} // namespace vtr::net::testing
