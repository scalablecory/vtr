// A listening socket that belongs to no completion port, for a thread that accepts for others:
// what it takes can be attached to any port (port::attach), whose thread serves it. A socket
// that `tcp_listener` took is attached already, and Windows does not let it change over.
//
//   accepting thread: listener.announce_by(event); wait for the event;
//                     while (auto one = listener.accept()) pass *one on;
//   serving thread:   if (port.attach(one)) serve(iocp::tcp6_stream(port, one));
//
// net-windows deals the connections of a program on every core out by it (decision 0289).
#pragma once

#include <vtr/io/address.hpp>
#include <vtr/io/error.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/iocp/port.hpp>

namespace vtr::iocp {

// See the top of this file. IPv6 and IPv4 clients alike, as tcp6_listener. Of one thread at a
// time; no port need be there.
class unattached_listener {
public:
  // What accept() fails with when nobody waits, and never otherwise.
  static constexpr io::error nobody = io::error::canceled;

  // Listens; the queue and its limit, and what it throws, are as tcp6_listener::listen's.
  // `options.nodelay` is the accepted sockets'; registered_io is not for this one:
  // invalid_argument.
  explicit unattached_listener(const io::ipv6_endpoint& at, int backlog = 128,
                               const tcp_options& options = {});
  unattached_listener(const unattached_listener&) = delete;
  unattached_listener& operator=(const unattached_listener&) = delete;
  ~unattached_listener();

  // Who came first, at once: a connected socket that is the caller's to attach or to close
  // (discard). Other errors: connection_reset or connection_aborted, a client that went before
  // it was taken; no_descriptors, no_buffer_space; closed, after close(); what else Windows
  // says.
  io::result<native_socket> accept() noexcept;
  // From now on Windows sets `event`, an event's HANDLE, when somebody has come since the last
  // accept, or before this call. Throws: io_failure, state_conflict (closed).
  void announce_by(void* event);
  // The address and port it listens at; the unspecified address and port 0 once it is closed.
  [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept;
  // Who still waits is reset.
  void close() noexcept;

private:
  native_socket socket_ = no_socket;
};

// Closes a socket that no port has; for one that nobody serves.
void discard(native_socket socket) noexcept;

} // namespace vtr::iocp
