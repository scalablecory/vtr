// IP_MTU_DISCOVER and IPV6_MTU_DISCOVER (ip(7), ipv6(7)).
#include <vtr/uring/never_fragment.hpp>

#include <netinet/in.h>
#include <sys/socket.h>

namespace vtr::uring {

bool never_fragment(int fd) noexcept {
  int family = 0, before = 0;
  ::socklen_t size = sizeof family;
  if (::getsockopt(fd, SOL_SOCKET, SO_DOMAIN, &family, &size) != 0)
    return false;
  size = sizeof before;
  if (::getsockopt(fd, IPPROTO_IP, IP_MTU_DISCOVER, &before, &size) != 0)
    return false;
  constexpr int probe = IP_PMTUDISC_PROBE;
  static_assert(probe == IPV6_PMTUDISC_PROBE);
  if (::setsockopt(fd, IPPROTO_IP, IP_MTU_DISCOVER, &probe, sizeof probe) != 0)
    return false;
  if (family == AF_INET ||
      ::setsockopt(fd, IPPROTO_IPV6, IPV6_MTU_DISCOVER, &probe, sizeof probe) == 0)
    return true;
  (void)::setsockopt(fd, IPPROTO_IP, IP_MTU_DISCOVER, &before, sizeof before);
  return false;
}

} // namespace vtr::uring
