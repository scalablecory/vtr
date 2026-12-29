// What the tool asks its operating system, on real sockets of this computer.
#include "../system.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>

#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vtr/testing/testing.hpp>

namespace {

// A UDP socket that sends to itself.
class to_itself {
public:
  to_itself() : fd_(::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0)) {
    ::sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ::socklen_t size = sizeof at;
    auto* const address = reinterpret_cast<::sockaddr*>(&at);
    REQUIRE(fd_ >= 0 && ::bind(fd_, address, size) == 0);
    REQUIRE(::getsockname(fd_, address, &size) == 0 && ::connect(fd_, address, size) == 0);
  }
  to_itself(const to_itself&) = delete;
  to_itself& operator=(const to_itself&) = delete;
  ~to_itself() { ::close(fd_); }

  [[nodiscard]] int fd() const noexcept { return fd_; }
  std::size_t send(std::size_t count) const {
    const std::array<std::byte, 1200> one{};
    std::size_t sent = 0;
    for (std::size_t i = 0; i < count; ++i)
      sent += ::send(fd_, one.data(), one.size(), 0) == static_cast<::ssize_t>(one.size());
    return sent;
  }
  std::size_t read_all() const {
    std::array<std::byte, 1200> one;
    std::size_t got = 0;
    while (::recv(fd_, one.data(), one.size(), 0) > 0)
      ++got;
    return got;
  }

private:
  int fd_;
};

// The most that the system lets a program ask for, in bytes.
long allowed() {
  long out = 0;
  if (std::FILE* const file = std::fopen("/proc/sys/net/core/rmem_max", "re")) {
    // NOLINTNEXTLINE(cert-err34-c): a number that the kernel wrote
    if (std::fscanf(file, "%ld", &out) != 1)
      out = 0;
    std::fclose(file);
  }
  return out;
}

} // namespace

TEST_CASE("load: what comes to a full socket is counted, and one that is to hold more does") {
  const to_itself plain;
  CHECK_EQ(load::dropped_by(plain.fd()), 0u);
  const std::size_t sent = plain.send(8'000);
  const std::size_t held = plain.read_all();
  CHECK(held > 0);
  CHECK(held < sent);
  CHECK_EQ(load::dropped_by(plain.fd()), sent - held);

  const to_itself larger;
  load::hold_more(larger.fd());
  const std::size_t sent_there = larger.send(8'000);
  const std::size_t held_there = larger.read_all();
  CHECK_EQ(load::dropped_by(larger.fd()), sent_there - held_there);
  if (allowed() >= 4 << 20) // else there is no more to have than the usual size
    CHECK(held_there > 5 * held);
}
