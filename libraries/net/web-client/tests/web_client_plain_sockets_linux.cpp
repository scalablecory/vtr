// plain_sockets.hpp on Linux.
#include "plain_sockets.hpp"
#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vtr/testing/testing.hpp>

namespace fixture {

native_socket listen_on_loopback(std::uint16_t* out_port) {
  const int door = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  sockaddr_in at{};
  at.sin_family = AF_INET;
  at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t size = sizeof(at);
  REQUIRE(::bind(door, reinterpret_cast<sockaddr*>(&at), size) == 0);
  REQUIRE(::listen(door, 16) == 0);
  ::getsockname(door, reinterpret_cast<sockaddr*>(&at), &size);
  *out_port = ntohs(at.sin_port);
  return door;
}

native_socket take(native_socket door) {
  return ::accept(static_cast<int>(door), nullptr, nullptr);
}

bool hear(native_socket client) {
  char heard[4096];
  return ::recv(static_cast<int>(client), heard, sizeof(heard), 0) > 0;
}

void end_with(native_socket client, std::string_view said) {
  const int to = static_cast<int>(client);
  (void)::send(to, said.data(), said.size(), MSG_NOSIGNAL);
  ::close(to);
}

void stop(native_socket door, std::thread& taking) {
  ::shutdown(static_cast<int>(door), SHUT_RDWR); // ends the accept under way
  taking.join();
  ::close(static_cast<int>(door));
}

// The system takes no more connections there: its queue is full.
silent_door::silent_door() {
  const int door = ::socket(AF_INET6, SOCK_STREAM | SOCK_CLOEXEC, 0);
  held_.push_back(door);
  sockaddr_in6 at{};
  at.sin6_family = AF_INET6;
  at.sin6_addr.s6_addr[15] = 1;
  socklen_t size = sizeof(at);
  REQUIRE(::bind(door, reinterpret_cast<sockaddr*>(&at), size) == 0);
  REQUIRE(::listen(door, 0) == 0);
  ::getsockname(door, reinterpret_cast<sockaddr*>(&at), &size);
  port = ntohs(at.sin6_port);
  for (int waiting = 0; waiting < 3; ++waiting) {
    const int each = ::socket(AF_INET6, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    (void)::connect(each, reinterpret_cast<sockaddr*>(&at), size);
    held_.push_back(each);
  }
}
silent_door::~silent_door() {
  for (const native_socket each : held_)
    ::close(static_cast<int>(each));
}

all_descriptors::all_descriptors() {
  rlimit limit{};
  ::getrlimit(RLIMIT_NOFILE, &limit);
  limit_before_ = limit.rlim_cur;
  limit.rlim_cur = 64;
  ::setrlimit(RLIMIT_NOFILE, &limit);
  for (int one = 0; (one = ::open("/dev/null", O_RDONLY | O_CLOEXEC)) >= 0;)
    taken_.push_back(one);
}
all_descriptors::~all_descriptors() {
  for (const native_socket one : taken_)
    ::close(static_cast<int>(one));
  rlimit limit{};
  ::getrlimit(RLIMIT_NOFILE, &limit);
  limit.rlim_cur = limit_before_;
  ::setrlimit(RLIMIT_NOFILE, &limit);
}

} // namespace fixture
