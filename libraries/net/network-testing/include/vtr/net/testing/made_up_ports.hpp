// The streams, listeners, UDP sockets and names of a made_up_network (made_up_network.hpp
// beside this, which makes them): what a program gets from it, as from its system's network.
// They are used as each network's are (vtr/net/network.hpp), and end before their network.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/sim/devices.hpp>

namespace vtr::net::testing {

class made_up_network;

// One end of a connection: the simulator's stream with the addresses of both ends. A write
// waits while the other end has 64 KiB that it has not read.
class made_up_stream : public sim::stream {
public:
  made_up_stream() noexcept = default;
  made_up_stream(sim::stream below, io::ipv6_endpoint own, io::ipv6_endpoint other) noexcept
      : sim::stream(std::move(below)), own_(own), other_(other) {}
  [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept { return own_; }
  [[nodiscard]] io::ipv6_endpoint peer_endpoint() const noexcept { return other_; }

private:
  io::ipv6_endpoint own_, other_;
};

namespace detail {

struct network_state; // src/state.hpp's: a made_up_network's machines and doors
struct door;          // a port that somebody listens on

// The slot_awaiter policy of an accept.
struct accept_ops {
  using backend_type = sim::io_backend;
  using table_type = sim::io_backend::table_type;
  using params_type = door*;
  using result_type = io::outcome<made_up_stream>;
  static table_type& table(backend_type& b) noexcept { return b.table(); }
  static io::result<bool> submit(backend_type& b, table_type::slot& s, door* const& at);
  static void cancel(backend_type& b, table_type::slot& s);
  static result_type finish(backend_type& b, table_type::slot& s);
  static result_type fail(io::error why, vtr::lease&&) { return std::unexpected(why); }
  static bool outcome(io::error code) noexcept { return io::is_accept_outcome(code); }
};

void close_door(door*& at) noexcept;
io::ipv6_endpoint place_of(const door* at) noexcept;

} // namespace detail

// A listener. 128 connections wait for an accept; for more the port is silent.
class made_up_listener {
public:
  using stream_type = made_up_stream;
  using endpoint_type = io::ipv6_endpoint;
  made_up_listener() noexcept = default;
  made_up_listener(sim::io_backend& backend, detail::door* at) noexcept
      : backend_(&backend), door_(at) {}
  made_up_listener(made_up_listener&& other) noexcept
      : backend_(other.backend_), door_(std::exchange(other.door_, nullptr)) {}
  made_up_listener& operator=(made_up_listener&& other) noexcept {
    if (this != &other) {
      close();
      backend_ = other.backend_;
      door_ = std::exchange(other.door_, nullptr);
    }
    return *this;
  }
  ~made_up_listener() { close(); }

  // Values: the stream, `canceled`, and `closed` once the listener is.
  io::slot_awaiter<detail::accept_ops> accept(io::cancel_token stop = {}) {
    return {*backend_, vtr::lease{}, door_, stop};
  }
  [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept {
    return detail::place_of(door_);
  }
  // Connections that nobody accepted are reset.
  void close() noexcept { detail::close_door(door_); }

private:
  sim::io_backend* backend_ = nullptr;
  detail::door* door_ = nullptr; // the backend's; null once closed
};

// A UDP socket. Datagrams reach the sockets of this machine, and on another one a
// datagram_server (vtr/net/testing/datagram_server.hpp); where there is none they are lost.
class made_up_socket {
  using below = sim::datagram_socket;

public:
  using endpoint_type = io::ipv6_endpoint;

  // The simulator's receive, with this network's addresses.
  class receive_awaiter {
  public:
    receive_awaiter(io::slot_awaiter<below::recv_ops>&& inner, const made_up_socket& of) = delete;
    receive_awaiter(below& socket, vtr::lease room, io::cancel_token stop,
                    const made_up_socket& of) noexcept
        : inner_(socket.receive_from(std::move(room), stop)), of_(&of) {}
    bool await_ready() noexcept { return inner_.await_ready(); }
    bool await_suspend(std::coroutine_handle<> waiter) noexcept {
      return inner_.await_suspend(waiter);
    }
    io::completion<io::datagram_info<io::ipv6_endpoint>> await_resume();

  private:
    io::slot_awaiter<below::recv_ops> inner_;
    const made_up_socket* of_;
  };

  made_up_socket() noexcept = default;
  made_up_socket(detail::network_state& net, below socket, io::ipv6_endpoint at) noexcept
      : net_(&net), socket_(std::move(socket)), at_(at) {}

  // As every io::datagram_socket. The socket stays where it is while one waits.
  receive_awaiter receive_from(vtr::lease room, io::cancel_token stop = {}) {
    return {socket_, std::move(room), stop, *this};
  }
  io::slot_awaiter<below::send_ops> send_to(vtr::lease data, const io::ipv6_endpoint& to,
                                            io::cancel_token stop = {});
  [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept { return at_; }
  // io::whole_datagram_socket's: this network cuts nothing into fragments. A test of a system that
  // can't promise it, as an old Windows, sets `keeps_whole` to false, and back at its end.
  [[nodiscard]] static bool never_fragment() noexcept { return keeps_whole; }
  static inline bool keeps_whole = true;
  void close() noexcept { socket_.close(); }

private:
  detail::network_state* net_ = nullptr;
  below socket_;
  io::ipv6_endpoint at_;
};

// The names of a made_up_network, asked as a system's are: an address that is a text is itself,
// `localhost` this machine, and a name under `.local` that no machine here has is local_name.
class made_up_resolver {
public:
  explicit made_up_resolver(detail::network_state& net) noexcept : net_(&net) {}

  // `host` is read until the task has ended. How it ended is the result's `code`.
  vtr::task<dns::result> resolve(std::string_view host, dns::family kind,
                                 io::cancel_token stop = {});
  // The form that dns::connector calls, with type_a or type_aaaa.
  vtr::task<dns::result> resolve(const char* host, std::uint16_t type, io::cancel_token stop);

private:
  detail::network_state* net_;
};

} // namespace vtr::net::testing
