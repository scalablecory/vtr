#include <vtr/uring/tap.hpp>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <linux/if_tun.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

namespace vtr::uring {

io::result<tap_device> tap_device::open(ring& r, const char* name, io::mac_address mac,
                                        std::uint32_t tx_queue) noexcept {
  int fd = ::open("/dev/net/tun", O_RDWR | O_CLOEXEC);
  if (fd < 0)
    return std::unexpected(from_errno(errno));
  ::ifreq ifr{};
  ifr.ifr_flags = IFF_TAP | IFF_NO_PI;
  std::strncpy(ifr.ifr_name, name, IFNAMSIZ - 1);
  if (::ioctl(fd, TUNSETIFF, &ifr) < 0) {
    int e = errno;
    ::close(fd);
    return std::unexpected(from_errno(e));
  }
  // The MTU of the interface (ifr_name now holds the name the kernel gave it).
  const int q = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (q < 0 || ::ioctl(q, SIOCGIFMTU, &ifr) < 0) {
    int e = errno;
    if (q >= 0)
      ::close(q);
    ::close(fd);
    return std::unexpected(from_errno(e));
  }
  ::close(q);
  tap_device d;
  d.h_ = fd_handle(r, fd);
  d.mtu_ = static_cast<std::uint16_t>(std::clamp(ifr.ifr_mtu, 576, 1500));
  d.mac_ = mac;
  d.tx_queue_ = tx_queue;
  d.shared_ = new shared{};
  d.stats_ = &d.shared_->stats;
  return d;
}

tap_device::tap_device(tap_device&& o) noexcept
    : h_(std::move(o.h_)), mac_(o.mac_), tx_queue_(o.tx_queue_), mtu_(o.mtu_),
      shared_(std::exchange(o.shared_, nullptr)), stats_(std::exchange(o.stats_, nullptr)) {}

tap_device& tap_device::operator=(tap_device&& o) noexcept {
  if (this != &o) {
    this->~tap_device();
    new (this) tap_device(std::move(o));
  }
  return *this;
}

tap_device::~tap_device() {
  if (!shared_)
    return;
  ring& r = h_.owner();
  h_.close();
  // In-flight transmits reference `shared_`; wait for them before freeing it.
  while (shared_->in_flight)
    r.wait(time::instant::max());
  delete shared_;
}

io::result<void> tap_device::try_transmit(vtr::lease l) noexcept {
  ring& r = h_.owner();
  if (shared_->in_flight >= tx_queue_) {
    ++shared_->stats.tx_dropped;
    return std::unexpected(io::error::no_buffer_space);
  }
  auto& table = r.table();
  auto* s = table.allocate();
  if (!s) {
    ++shared_->stats.tx_dropped;
    return std::unexpected(io::error::no_buffer_space);
  }
  ::io_uring_sqe* e = r.sqe();
  if (!e) {
    table.release(*s);
    ++shared_->stats.tx_dropped;
    return std::unexpected(io::error::no_buffer_space);
  }
  s->buffer = std::move(l);
  auto b = s->buffer.bytes();
  e->opcode = IORING_OP_WRITE;
  e->fd = h_.fd();
  e->addr = reinterpret_cast<std::uint64_t>(b.data());
  e->len = static_cast<std::uint32_t>(b.size());
  e->off = ~std::uint64_t{0};
  e->user_data = table.id_of(*s).pack();
  s->payload.on_terminal = [](void* ctx, std::int64_t res) noexcept {
    auto* sh = static_cast<shared*>(ctx);
    --sh->in_flight;
    if (res < 0)
      ++sh->stats.tx_errors;
  };
  s->payload.ctx = shared_;
  ++shared_->in_flight;
  ++shared_->stats.tx_frames;
  // Fire and forget: the slot is abandoned at once, so its terminal completion releases the
  // buffer back to its pool.
  table.abandon(*s);
  return {};
}

} // namespace vtr::uring
