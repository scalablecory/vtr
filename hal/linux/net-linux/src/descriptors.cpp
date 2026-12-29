// How many descriptors this process may have open, and why it gets no more. A connection is one.
#include <vtr/net/system_network.hpp>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <span>
#include <string_view>
#include <sys/eventfd.h>
#include <sys/resource.h>
#include <unistd.h>

namespace vtr::net {

void detail::raise_descriptor_limit() noexcept {
  // Once: what the program sets after its first listener stays.
  [[maybe_unused]] static const bool tried = [] {
    ::rlimit now{};
    if (::getrlimit(RLIMIT_NOFILE, &now) == 0 && now.rlim_cur < now.rlim_max) {
      now.rlim_cur = now.rlim_max;
      // Refused where the hard limit is over fs.nr_open, or by a filter: the old one stays.
      (void)::setrlimit(RLIMIT_NOFILE, &now);
    }
    return true;
  }();
}

namespace {
// Whether the whole system is out of files, and not this process alone. accept has one code for
// both, so this asks for another one.
bool system_is_full() noexcept {
  const int one = ::eventfd(0, EFD_CLOEXEC);
  if (one < 0)
    return errno == ENFILE;
  ::close(one);
  return false;
}
} // namespace

std::string_view system_network::why_full(io::error why, std::span<char> room) noexcept {
  if (why != io::error::no_descriptors)
    return "the system has no memory for another one";
  if (system_is_full())
    return "this system has as many files open as it may (sysctl fs.file-max)";
  ::rlimit now{};
  (void)::getrlimit(RLIMIT_NOFILE, &now); // fails for no reason that there can be here
  const auto own = static_cast<unsigned long long>(now.rlim_cur);
  const auto most = static_cast<unsigned long long>(now.rlim_max);
  const int size =
      own < most
          ? std::snprintf(room.data(), room.size(),
                          "this program may have %llu files and connections open, although the "
                          "system allows it %llu",
                          own, most)
          : std::snprintf(room.data(), room.size(),
                          "this program may have %llu files and connections open. LimitNOFILE= in "
                          "systemd, --ulimit nofile= in Docker or /etc/security/limits.conf raise "
                          "that",
                          own);
  if (size < 0 || room.empty())
    return {};
  return {room.data(), std::min(static_cast<std::size_t>(size), room.size() - 1)};
}

} // namespace vtr::net
