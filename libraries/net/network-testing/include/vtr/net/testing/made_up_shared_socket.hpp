// A UDP port that several cores of a made-up machine have (net::on_core::bind_beside): each has a
// socket of its own there, and who sends is given to one of them by a hash of the address, as on
// Linux and Windows. When a socket comes or goes the senders are divided anew, as on Linux. That a
// datagram reached nobody is told to the socket that sent, or to a later sender when two sent at
// the same moment.
//
// Not modelled: Windows' several sockets for each core, a full socket (nothing is lost here), and
// another program that shares the port.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <list>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/sync/sync.hpp>

namespace vtr::net::testing {

namespace detail {

// One such port, with what came for each of its sockets.
class made_up_udp_port {
public:
  struct arrival {
    io::outcome<io::datagram_info<io::ipv6_endpoint>> what;
    std::vector<std::byte> bytes;
  };
  struct member {
    explicit member(exec::executor& loop) noexcept : waiting(loop) {}
    std::deque<arrival> there;
    sync::wait_list waiting;
    bool closed = false;
  };

  made_up_udp_port(exec::executor& loop, made_up_socket socket);
  made_up_udp_port(const made_up_udp_port&) = delete;
  made_up_udp_port& operator=(const made_up_udp_port&) = delete;

  [[nodiscard]] bool open_at(std::uint16_t port) const noexcept {
    return !here_.empty() && socket_.local_endpoint().port() == port;
  }
  member& join();
  void leave(member& one) noexcept; // the last one closes the port
  [[nodiscard]] made_up_socket& socket() noexcept { return socket_; }
  // For a datagram that `one` sends.
  made_up_socket& sends(member* one) noexcept;

private:
  static task<void> take(made_up_udp_port& me);
  exec::executor* loop_;
  made_up_socket socket_;
  std::list<member> all_;       // also those that have left, for who still waits there
  std::vector<member*> here_;   // in the order in which they came
  member* sent_last_ = nullptr; // of all_
  std::vector<std::byte> room_; // of the receive
  task<void> takes_;
};

// Those of the one machine that there is at a time. made_up_cores empties it.
struct made_up_udp_ports {
  static inline std::list<made_up_udp_port> all;
  // The hash of a sender; none: its port.
  static inline std::function<std::size_t(const io::ipv6_endpoint&)> hash;
  // The port that a sender's router shows, by the sender's own; none: that one.
  static inline std::map<std::uint16_t, std::uint16_t> shown;
  static std::uint16_t shown_of(std::uint16_t own);
  static std::uint16_t own_of(std::uint16_t seen); // 0 when it is nobody's any more
};

} // namespace detail

// One core's socket there: io::datagram_socket.
class made_up_shared_socket {
  using port = detail::made_up_udp_port;

public:
  using endpoint_type = io::ipv6_endpoint;

  // Throws: as made_up_network::bind, when it is the first there.
  made_up_shared_socket(made_up_network& net, const io::ipv6_endpoint& at);
  made_up_shared_socket(made_up_shared_socket&& other) noexcept
      : port_(other.port_), mine_(std::exchange(other.mine_, nullptr)) {}
  made_up_shared_socket& operator=(made_up_shared_socket&&) = delete;
  ~made_up_shared_socket() { close(); }

  // One receive. The socket's port lasts as long as made_up_cores::run.
  class receiving : sync::wait_awaiter_base {
  public:
    receiving(port::member* from, vtr::lease room, io::cancel_token stop) noexcept
        : from_(from), room_(std::move(room)), stop_(stop) {}
    [[nodiscard]] bool await_ready() const noexcept {
      return from_ == nullptr || from_->closed || !from_->there.empty();
    }
    bool await_suspend(std::coroutine_handle<> waiter) noexcept {
      return from_->waiting.enqueue(w, waiter, stop_);
    }
    io::completion<io::datagram_info<io::ipv6_endpoint>> await_resume();

  private:
    port::member* from_;
    vtr::lease room_;
    io::cancel_token stop_;
  };
  receiving receive_from(vtr::lease room, io::cancel_token stop = {}) noexcept {
    return {mine_, std::move(room), stop};
  }
  auto send_to(vtr::lease data, const io::ipv6_endpoint& to, io::cancel_token stop = {}) {
    const std::uint16_t own = detail::made_up_udp_ports::own_of(to.port());
    return port_->sends(mine_).send_to(std::move(data), {to.address(), own}, stop);
  }
  [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept {
    return port_->socket().local_endpoint();
  }
  // As made_up_network's: it holds all that comes.
  [[nodiscard]] static std::string_view hold_datagrams(std::size_t /*bytes*/,
                                                       std::span<char> /*room*/) noexcept {
    return {};
  }
  // As made_up_socket's.
  [[nodiscard]] static bool never_fragment() noexcept { return made_up_socket::never_fragment(); }
  void close() noexcept;

private:
  port* port_;
  port::member* mine_; // null once closed
};

} // namespace vtr::net::testing
