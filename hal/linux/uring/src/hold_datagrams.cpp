// SO_RCVBUF, and what became of it (socket(7)).
#include <vtr/uring/hold_datagrams.hpp>

#include <algorithm>
#include <cstdio>
#include <limits>
#include <sys/socket.h>
#include <unistd.h>

namespace vtr::uring {

namespace {
// What the socket holds, in the unit in which it is asked for: the kernel tells the double.
// Negative when it cannot be asked.
int held_by(int fd) noexcept {
  int doubled = 0;
  ::socklen_t size = sizeof doubled;
  return ::getsockopt(fd, SOL_SOCKET, SO_RCVBUF, &doubled, &size) == 0 ? doubled / 2 : -1;
}

void ask(int fd, int wanted) noexcept {
  (void)::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &wanted, sizeof wanted);
}

// What a socket gets that asks for `wanted`, tried on one of its own: the kernel cuts the
// request to net.core.rmem_max, which a container cannot always read, and would make a socket
// smaller that holds more than that. Negative when it cannot be tried.
int given_for(int wanted) noexcept {
  const int trial = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (trial < 0)
    return -1;
  ask(trial, wanted);
  const int given = held_by(trial);
  ::close(trial);
  return given;
}
} // namespace

std::string_view hold_datagrams(int fd, std::size_t bytes, std::span<char> room) noexcept {
  constexpr std::size_t most = std::numeric_limits<int>::max() / 2; // what it can tell
  const int wanted = static_cast<int>(std::min(bytes, most));
  int held = held_by(fd);
  if (held < 0 || held >= wanted)
    return {};
  if (given_for(wanted) > held) {
    ask(fd, wanted);
    held = held_by(fd);
  }
  if (held >= wanted || room.empty())
    return {};
  const int size = std::snprintf(
      room.data(), room.size(),
      "while this program is busy, the system holds %d KiB of the UDP datagrams that come and "
      "loses the rest; the program asked for %d KiB, which sysctl net.core.rmem_max=%d allows",
      held / 1024, wanted / 1024, wanted);
  if (size < 0)
    return {};
  return {room.data(), std::min(static_cast<std::size_t>(size), room.size() - 1)};
}

} // namespace vtr::uring
