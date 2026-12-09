#include <vtr/uring/doorbell.hpp>

#include <cerrno>
#include <cstdint>
#include <sys/eventfd.h>
#include <unistd.h>

namespace vtr::uring {

io::result<doorbell> doorbell::open(uring::ring& r) noexcept {
  // Non-blocking: io_uring polls it and reads when it is readable.
  const int fd = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  if (fd < 0)
    return std::unexpected(from_errno(errno));
  doorbell d;
  d.h_ = fd_handle(r, fd);
  return d;
}

void doorbell::ring() noexcept {
  const std::uint64_t one = 1;
  // EAGAIN only when the count would pass 2^64 - 2: the owner then has rings to read anyway.
  while (::write(h_.fd(), &one, sizeof one) < 0 && errno == EINTR) {
  }
}

} // namespace vtr::uring
