// recvmmsg(2) for the UDP sockets' receive_waiting.
#include <vtr/uring/net6.hpp>
#include <vtr/uring/waiting.hpp>

#include <algorithm>
#include <array>
#include <cerrno>
#include <netinet/in.h>
#include <sys/socket.h>

namespace vtr::uring::detail {

namespace {
// So many with one call of the system. Its cost is spread over them, and their headers lie on
// the stack.
constexpr std::size_t for_one_call = 16;

// The room of either family's address.
union address {
  ::sockaddr_in6 six;
  ::sockaddr_in four;
};

void source_of(const address& from, io::ipv4_endpoint& out) noexcept {
  out = from_sockaddr(from.four);
}
void source_of(const address& from, io::ipv6_endpoint& out) noexcept {
  out = from.four.sin_family == AF_INET ? io::ipv6_endpoint(from_sockaddr(from.four))
                                        : from_sockaddr(from.six);
}

template <class Endpoint>
std::size_t take(int fd, std::span<io::waiting_datagram<Endpoint>> into) noexcept {
  std::size_t taken = 0;
  while (taken < into.size()) {
    const auto part = into.subspan(taken, std::min(for_one_call, into.size() - taken));
    std::array<::mmsghdr, for_one_call> headers{};
    std::array<::iovec, for_one_call> rooms;
    std::array<address, for_one_call> sources;
    for (std::size_t i = 0; i < part.size(); ++i) {
      rooms[i] = {part[i].room.data(), part[i].room.size()};
      headers[i].msg_hdr.msg_name = &sources[i];
      headers[i].msg_hdr.msg_namelen = sizeof sources[i];
      headers[i].msg_hdr.msg_iov = &rooms[i];
      headers[i].msg_hdr.msg_iovlen = 1;
    }
    int came = 0;
    do {
      came =
          ::recvmmsg(fd, headers.data(), static_cast<unsigned>(part.size()), MSG_DONTWAIT, nullptr);
    } while (came < 0 && errno == EINTR);
    if (came <= 0)
      break;
    for (std::size_t i = 0; i < static_cast<std::size_t>(came); ++i) {
      part[i].size = headers[i].msg_len;
      part[i].truncated = (headers[i].msg_hdr.msg_flags & MSG_TRUNC) != 0;
      source_of(sources[i], part[i].source);
    }
    taken += static_cast<std::size_t>(came);
    if (static_cast<std::size_t>(came) < part.size())
      break;
  }
  return taken;
}
} // namespace

std::size_t take_waiting(int fd, std::span<io::waiting_datagram<io::ipv4_endpoint>> into) noexcept {
  return take(fd, into);
}
std::size_t take_waiting(int fd, std::span<io::waiting_datagram<io::ipv6_endpoint>> into) noexcept {
  return take(fd, into);
}

} // namespace vtr::uring::detail
