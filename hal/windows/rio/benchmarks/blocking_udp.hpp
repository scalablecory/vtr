// An ordinary UDP socket used as in a program without a library: `sendto` and `recvfrom`,
// which hold the thread until they are done. What the benchmarks compare with.
#pragma once

#include <cstdint>
#include <vtr/iocp/net.hpp>

#ifndef NOMINMAX
#define NOMINMAX // or Windows' headers make a macro of max
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
// After winsock2.h, which has to come first.
#include <mstcpip.h>

namespace vtr::rio::benchmarks {

inline constexpr int receive_room = 4 << 20; // SO_RCVBUF

inline void set_option(::SOCKET socket, int level, int option, int value) {
  if (::setsockopt(socket, level, option, reinterpret_cast<const char*>(&value), sizeof value) != 0)
    __builtin_trap();
}

// On 127.0.0.1, at a port that Windows chooses. Another object has started Winsock: a port.
class blocking_udp {
public:
  // A receive gives up after `patience_ms`.
  explicit blocking_udp(int patience_ms) : socket_(::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)) {
    const auto at = iocp::to_native(
        io::ipv4_endpoint{io::ipv4_address::from_octets(127, 0, 0, 1), std::uint16_t{0}});
    if (socket_ == INVALID_SOCKET ||
        ::bind(socket_, reinterpret_cast<const ::sockaddr*>(at.bytes.data()), at.size) != 0)
      __builtin_trap();
    set_option(socket_, SOL_SOCKET, SO_RCVBUF, receive_room);
    set_option(socket_, SOL_SOCKET, SO_RCVTIMEO, patience_ms);
  }
  blocking_udp(const blocking_udp&) = delete;
  blocking_udp& operator=(const blocking_udp&) = delete;
  ~blocking_udp() { ::closesocket(socket_); }

  // Every send from here on is cut into datagrams of `bytes`.
  void cut_sends(int bytes) { set_option(socket_, IPPROTO_UDP, UDP_SEND_MSG_SIZE, bytes); }

  iocp::socket_address address() const {
    iocp::socket_address at;
    at.size = static_cast<std::int32_t>(at.bytes.size());
    if (::getsockname(socket_, reinterpret_cast<::sockaddr*>(at.bytes.data()), &at.size) != 0)
      __builtin_trap();
    return at;
  }
  bool send(const char* bytes, int size, const iocp::socket_address& to) {
    return ::sendto(socket_, bytes, size, 0, reinterpret_cast<const ::sockaddr*>(to.bytes.data()),
                    to.size) == size;
  }
  // The datagram's size, or -1 when none came in time.
  int receive(char* room, int size, iocp::socket_address& from) {
    from.size = static_cast<std::int32_t>(from.bytes.size());
    return ::recvfrom(socket_, room, size, 0, reinterpret_cast<::sockaddr*>(from.bytes.data()),
                      &from.size);
  }

private:
  ::SOCKET socket_;
};

} // namespace vtr::rio::benchmarks
