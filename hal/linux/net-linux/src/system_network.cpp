// system_network: making its ring, saying why there is none, and IPv4 without IPv6.
#include <cerrno>
#include <ctime>
#include <linux/io_uring.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <vtr/core/panic.hpp>
#include <vtr/io/error.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/uring/net.hpp>

namespace vtr::net {

namespace {

// Asks the kernel once more for the smallest ring, because ring::init's code does not tell a
// call that it does not know from one that it refuses.
[[noreturn]] void raise_no_ring(io::error given) {
  ::io_uring_params plain{};
  const long fd = ::syscall(__NR_io_uring_setup, 1, &plain);
  const int why = fd < 0 ? errno : 0;
  if (fd >= 0)
    ::close(static_cast<int>(fd));
  if (why == ENOSYS)
    raise<io_failure>(system_error::left_out);
  if (why == EPERM || why == EACCES)
    raise<io_failure>(system_error::forbidden);
  if (given == io::error::no_buffer_space || given == io::error::no_descriptors)
    raise<out_of_space>(system_error::no_memory);
  raise<io_failure>(system_error::too_old);
}

// Whether IPv6 sockets can be opened. Not because there is no descriptor just now: then the
// connections say that.
bool opens_ipv6() noexcept {
  const int fd = ::socket(AF_INET6, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd >= 0)
    ::close(fd);
  return fd >= 0 || (errno != EAFNOSUPPORT && errno != EPERM && errno != EACCES);
}

// What is written goes when it is written (vtr/net/network.hpp).
constexpr uring::tcp_options at_once{.nodelay = true};

// Over an IPv4 socket. The stream reads and writes as any other; its endpoints are not
// asked for by those who hold it as a byte stream.
task<io::outcome<uring::tcp6_stream>> connect_ipv4(uring::ring& ring, io::ipv6_endpoint to,
                                                   io::cancel_token stop) {
  if (!to.is_v4())
    raise<connection_failure>(errc::network_unreachable);
  auto made = co_await uring::connect(ring, to.v4(), stop, at_once);
  if (!made)
    co_return std::unexpected(made.error());
  co_return uring::tcp6_stream(ring, made->release());
}

} // namespace

std::uint64_t system_time::unix_ms() const noexcept {
  ::timespec now{};
  ::clock_gettime(CLOCK_REALTIME, &now);
  return static_cast<std::uint64_t>(now.tv_sec) * 1000 +
         static_cast<std::uint64_t>(now.tv_nsec) / 1'000'000;
}

system_network::system_network() : has_ipv6_(opens_ipv6()) {
  if (const auto made = ring_.init(); !made)
    raise_no_ring(made.error());
}

system_network::~system_network() {
  detail::let_go(loop_, ring_, [this] { return ring_.table().in_use() != 0; });
  // ~ring cancels what is still under way and resumes who waits for it: one that receives again
  // after each end would keep it from ending.
  ring_.table().for_each_live([](const uring::ring::table_type::slot& s) {
    if (s.payload.fd >= 0 && !s.payload.fd_closed)
      vtr::panic("net: a stream or socket is still open, with an operation under way, as its "
                 "network goes: close it first");
  });
}

task<io::outcome<uring::tcp6_stream>> system_network::connect(io::ipv6_endpoint to,
                                                              io::cancel_token stop) {
  return has_ipv6_ ? uring::connect(ring_, to, stop, at_once) : connect_ipv4(ring_, to, stop);
}

} // namespace vtr::net
