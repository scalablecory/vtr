// SO_RCVBUF, and what became of it (socket(7)).
#include <vtr/uring/hold_datagrams.hpp>

#include <algorithm>
#include <cstdio>
#include <limits>
#include <sys/socket.h>

namespace vtr::uring {

namespace {
// What the socket holds, in the unit in which it is asked for: the kernel tells the double.
// Negative when it cannot be asked.
int held_by(int fd) noexcept {
  int doubled = 0;
  ::socklen_t size = sizeof doubled;
  return ::getsockopt(fd, SOL_SOCKET, SO_RCVBUF, &doubled, &size) == 0 ? doubled / 2 : -1;
}
} // namespace

std::string_view hold_datagrams(int fd, std::size_t bytes, std::span<char> room) noexcept {
  constexpr std::size_t most = std::numeric_limits<int>::max() / 2; // what it can tell
  const int wanted = static_cast<int>(std::min(bytes, most));
  int held = held_by(fd);
  if (held < 0 || held >= wanted)
    return {};
  (void)::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &wanted, sizeof wanted);
  held = held_by(fd);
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
