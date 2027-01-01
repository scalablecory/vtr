// The UDP socket of one core of a program at a port that all its cores have
// (on_core::bind_beside, decision 0289). Windows gives each sender to one of the computer's
// processors by a hash of the addresses, and each processor to the socket that names it
// (SIO_CPU_AFFINITY), or to the first one when none does. So there is a socket for each processor,
// and a core has its part of them behind this one object: with 4 cores and 32 processors eight.
//
// At each of them one receive waits, into memory of its own. What has come is handed out in the
// order in which it came, one of each socket, so a loud one does not keep the others waiting. The
// datagram is copied from there. With one core it is a plain socket, and nothing of this is there.
#pragma once

#include <coroutine>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/iocp/port.hpp>
#include <vtr/sync/sync.hpp>

namespace vtr::net {

namespace detail {
// The sockets and what waits at them (cores_socket.cpp), for as long as somebody holds them: the
// socket, and a receive that has not ended when it goes.
struct cores_sockets;
class held_sockets {
public:
  held_sockets() noexcept = default;
  explicit held_sockets(cores_sockets* made) noexcept : it_(made) {} // with a count of one
  held_sockets(const held_sockets& other) noexcept;
  held_sockets(held_sockets&& other) noexcept : it_(std::exchange(other.it_, nullptr)) {}
  held_sockets& operator=(held_sockets other) noexcept {
    std::swap(it_, other.it_);
    return *this;
  }
  ~held_sockets();
  explicit operator bool() const noexcept { return it_ != nullptr; }
  cores_sockets* operator->() const noexcept { return it_; }

private:
  cores_sockets* it_ = nullptr;
};
} // namespace detail

// See the top of this file. io::datagram_socket. It belongs to its core's thread, one coroutine
// receives, and the socket stays where it is meanwhile.
class cores_socket {
  using plain = iocp::udp6_socket;

public:
  using endpoint_type = io::ipv6_endpoint;
  using info = io::datagram_info<endpoint_type>;
  // A datagram larger than this is reported as truncated: more than any that QUIC sends here.
  static constexpr std::size_t largest = 2048;

  // The part of `core` of `cores`. Throws: as iocp::udp6_socket::bind; std::bad_alloc.
  cores_socket(iocp::port& on, exec::executor& loop, const endpoint_type& at, std::size_t core,
               std::size_t cores);
  cores_socket(cores_socket&&) noexcept = default;
  cores_socket& operator=(cores_socket&&) = delete;
  ~cores_socket() { close(); }

  // One receive, awaited once.
  class receiving : sync::wait_awaiter_base {
    using direct = decltype(std::declval<plain&>().receive_from(vtr::lease{}, io::cancel_token{}));

  public:
    receiving(cores_socket& of, vtr::lease room, io::cancel_token stop);
    receiving(const receiving&) = delete;
    receiving& operator=(const receiving&) = delete;
    ~receiving() { sync::wait_list::abandon(w); } // while `of_` has the list
    bool await_ready() noexcept;
    bool await_suspend(std::coroutine_handle<> waiter) noexcept;
    // Values and throws are iocp::udp6_socket::receive_from's.
    io::completion<info> await_resume();

  private:
    struct made_by {
      made_by(plain& from, vtr::lease room, io::cancel_token stop)
          : it(from.receive_from(std::move(room), stop)) {}
      direct it;
    };
    detail::held_sockets of_; // none with one core, which has `direct_`
    std::optional<made_by> direct_;
    vtr::lease room_;
    io::cancel_token stop_;
  };
  receiving receive_from(vtr::lease room, io::cancel_token stop = {}) {
    return {*this, std::move(room), stop};
  }
  // From the port that all have, by the first of this core's sockets.
  auto send_to(vtr::lease data, const endpoint_type& to, io::cancel_token stop = {}) noexcept {
    return first().send_to(std::move(data), to, stop);
  }
  [[nodiscard]] endpoint_type local_endpoint() noexcept { return first().local_endpoint(); }
  // As system_network::hold_datagrams, for all of them together.
  [[nodiscard]] std::string_view hold_datagrams(std::size_t bytes, std::span<char> room) noexcept;
  // io::whole_datagram_socket's: of the socket that sends.
  bool never_fragment() noexcept { return first().never_fragment(); }
  // Whoever receives throws `closed`.
  void close() noexcept;

private:
  [[nodiscard]] plain& first() noexcept;
  plain alone_;              // with one core
  detail::held_sockets all_; // with more
};
static_assert(io::datagram_socket<cores_socket> && io::whole_datagram_socket<cores_socket>);

} // namespace vtr::net
