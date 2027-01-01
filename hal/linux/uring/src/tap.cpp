#include <vtr/uring/tap.hpp>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <linux/if_tun.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>
#include <utility>

namespace vtr::uring {

namespace {
struct opened {
  int fd;
  std::uint16_t mtu;
};
// Attaches to (or creates) TAP `name` with IFF_NO_PI and `extra` flags; `vnet` sets the
// virtio_net_hdr size and the offloads the kernel may use toward us (none). The MTU is
// the interface's, between 576 and 1500.
io::result<opened> open_tap(const char* name, short extra, bool vnet) noexcept {
  int fd = ::open("/dev/net/tun", O_RDWR | O_CLOEXEC);
  if (fd < 0)
    return std::unexpected(from_errno(errno));
  const auto fail = [fd](int e) {
    ::close(fd);
    return std::unexpected(from_errno(e));
  };
  ::ifreq ifr{};
  ifr.ifr_flags = static_cast<short>(IFF_TAP | IFF_NO_PI | extra);
  std::strncpy(ifr.ifr_name, name, IFNAMSIZ - 1);
  if (::ioctl(fd, TUNSETIFF, &ifr) < 0)
    return fail(errno);
  if (vnet) {
    int size = static_cast<int>(segmenting_tap_device::vnet_header);
    // TUNSETOFFLOAD 0: frames from the kernel come whole, their checksums computed (the
    // kernel takes our GSO frames with IFF_VNET_HDR whatever this says).
    if (::ioctl(fd, TUNSETVNETHDRSZ, &size) < 0 || ::ioctl(fd, TUNSETOFFLOAD, 0u) < 0)
      return fail(errno);
  }
  // The MTU of the interface (ifr_name now holds the name the kernel gave it).
  const int q = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (q < 0 || ::ioctl(q, SIOCGIFMTU, &ifr) < 0) {
    int e = errno;
    if (q >= 0)
      ::close(q);
    return fail(e);
  }
  ::close(q);
  return opened{fd, static_cast<std::uint16_t>(std::clamp(ifr.ifr_mtu, 576, 1500))};
}

// Whether a write's result says the interface is gone: EBADFD for a descriptor whose TAP
// was deleted, or EIO. Another errno (EINVAL for a frame the TAP refuses) is that frame's.
bool interface_gone(std::int64_t res) noexcept { return res == -EBADFD || res == -EIO; }
// Whether a read's completion failed the device: every code from_errno gives io_failure
// (EBADFD, EIO); the rest are the read's own (closed, canceled, a short lease).
bool read_failed_device(const io::completion<std::size_t>& done) noexcept {
  return !done.status && done.status.error() == io::error::io_failure;
}
} // namespace

io::result<tap_device> tap_device::open(ring& r, const char* name, io::mac_address mac,
                                        std::uint32_t tx_queue) noexcept {
  const auto o = open_tap(name, 0, false);
  if (!o)
    return std::unexpected(o.error());
  tap_device d;
  d.h_ = fd_handle(r, o->fd);
  d.mtu_ = o->mtu;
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

io::completion<std::size_t> tap_device::receive_awaiter::await_resume() {
  auto c = inner_.await_resume();
  if (read_failed_device(c))
    state_->failed = true;
  return io::packet_received(std::move(c));
}

io::outcome<void> tap_device::try_transmit(vtr::lease frame) {
  ring& r = h_.owner();
  if (!io::frame_fits(mtu_, frame.bytes()))
    vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
  if (shared_->failed)
    vtr::raise<vtr::io_failure>(io::error::io_failure);
  if (shared_->in_flight >= tx_queue_) {
    ++shared_->stats.tx_dropped;
    return std::unexpected(io::error::no_buffer_space);
  }
  auto& table = r.table();
  auto* slot = table.allocate();
  if (!slot) {
    ++shared_->stats.tx_dropped;
    return std::unexpected(io::error::no_buffer_space);
  }
  ::io_uring_sqe* e = r.sqe();
  if (!e) {
    table.release(*slot);
    ++shared_->stats.tx_dropped;
    return std::unexpected(io::error::no_buffer_space);
  }
  slot->buffer = std::move(frame);
  auto b = slot->buffer.bytes();
  e->opcode = IORING_OP_WRITE;
  e->fd = h_.fd();
  e->addr = reinterpret_cast<std::uint64_t>(b.data());
  e->len = static_cast<std::uint32_t>(b.size());
  e->off = ~std::uint64_t{0};
  e->user_data = table.id_of(*slot).pack();
  slot->payload.on_terminal = [](void* ctx, std::int64_t res) noexcept {
    auto* sh = static_cast<shared*>(ctx);
    --sh->in_flight;
    if (res < 0)
      ++sh->stats.tx_errors;
    sh->failed = sh->failed || interface_gone(res);
  };
  slot->payload.ctx = shared_;
  ++shared_->in_flight;
  ++shared_->stats.tx_frames;
  // Fire and forget: the slot is abandoned at once, so its terminal completion releases the
  // buffer back to its pool.
  table.abandon(*slot);
  return {};
}

// --- segmenting_tap_device ---------------------------------------------------------------

namespace {
namespace vnet {
inline constexpr std::uint8_t needs_csum = 1, gso_tcpv4 = 1, gso_tcpv6 = 4;
inline constexpr std::size_t flags = 0, gso_type = 1, hdr_len = 2, gso_size = 4, csum_start = 6,
                             csum_offset = 8;
} // namespace vnet

void put_le16(std::byte* p, std::size_t v) noexcept {
  p[0] = std::byte(static_cast<unsigned char>(v));
  p[1] = std::byte(static_cast<unsigned char>(v >> 8));
}
std::uint8_t at(std::span<const std::byte> f, std::size_t i) noexcept {
  return std::to_integer<std::uint8_t>(f[i]);
}

// NEEDS_CSUM for an unfragmented IPv4 TCP or UDP frame (the stack wrote the pseudo-header
// sum); other frames carry complete checksums. True if marked.
bool mark_checksum(std::byte* hdr, std::span<const std::byte> f) noexcept {
  if (f.size() < 34 || at(f, 12) != 0x08 || at(f, 13) != 0x00)
    return false;
  const std::size_t ihl = std::size_t{at(f, 14) & 0xfu} * 4;
  if ((at(f, 14) >> 4) != 4 || ihl < 20 || f.size() < 14 + ihl + 8 || (at(f, 20) & 0x3f) ||
      at(f, 21) != 0)
    return false;
  const std::uint8_t proto = at(f, 23);
  if (proto != 6 && proto != 17)
    return false;
  hdr[vnet::flags] = std::byte{vnet::needs_csum};
  put_le16(hdr + vnet::csum_start, 14 + ihl);
  put_le16(hdr + vnet::csum_offset, proto == 6 ? 16 : 6);
  return true;
}

// The header of a TCP frame for the kernel to cut (as virtio's gso_header): false if it is
// not an IPv4 or IPv6 TCP frame with a payload, IPv6 extension headers or an IPv4 fragment.
bool gso_header(std::byte* hdr, std::span<const std::byte> f, std::uint32_t segment_size) noexcept {
  if (f.size() < 14 + 20)
    return false;
  std::size_t ip_len;
  std::uint8_t type;
  if (at(f, 12) == 0x08 && at(f, 13) == 0x00) {
    ip_len = std::size_t{at(f, 14) & 0xfu} * 4;
    if ((at(f, 14) >> 4) != 4 || ip_len < 20 || at(f, 23) != 6 || (at(f, 20) & 0x3f) ||
        at(f, 21) != 0)
      return false;
    type = vnet::gso_tcpv4;
  } else if (at(f, 12) == 0x86 && at(f, 13) == 0xdd) {
    if ((at(f, 14) >> 4) != 6 || f.size() < 14 + 40 || at(f, 20) != 6)
      return false; // not TCP right after the fixed header
    ip_len = 40;
    type = vnet::gso_tcpv6;
  } else {
    return false;
  }
  const std::size_t tcp = 14 + ip_len;
  if (f.size() < tcp + 20)
    return false;
  const std::size_t headers = tcp + std::size_t{at(f, tcp + 12)} / 16 * 4;
  // CWR refused, as virtio-net's driver does (the TCP sender never puts it in a burst):
  // the same frames are taken on every segmenting device.
  if (headers < tcp + 20 || f.size() <= headers || (at(f, tcp + 13) & 0x80))
    return false;
  hdr[vnet::flags] = std::byte{vnet::needs_csum};
  hdr[vnet::gso_type] = std::byte{type};
  put_le16(hdr + vnet::hdr_len, headers);
  put_le16(hdr + vnet::gso_size, segment_size);
  put_le16(hdr + vnet::csum_start, tcp);
  put_le16(hdr + vnet::csum_offset, 16);
  return true;
}
} // namespace

// The counters, then per frame in flight its header and iovec pair (alive until the
// write's terminal completion), on a free list.
struct segmenting_tap_device::state {
  struct record {
    std::byte hdr[vnet_header];
    ::iovec iov[2];
    state* owner;
    record* next_free;
  };
  stats_t stats;
  std::uint32_t in_flight = 0;
  bool failed = false; // a read or write found the interface gone: until destruction
  record* records = nullptr;
  record* free = nullptr;
  std::uint32_t most = 0; // the records there are
  explicit state(std::uint32_t n) : records(new record[n]), most(n) {
    for (std::uint32_t i = 0; i < n; ++i) {
      records[i].owner = this;
      records[i].next_free = free;
      free = &records[i];
    }
  }
  ~state() { delete[] records; }
  state(const state&) = delete;
  state& operator=(const state&) = delete;
};

io::result<segmenting_tap_device> segmenting_tap_device::open(ring& r, const char* name,
                                                              io::mac_address mac,
                                                              std::uint32_t tx_queue) noexcept {
  const auto o = open_tap(name, IFF_VNET_HDR, true);
  if (!o)
    return std::unexpected(o.error());
  segmenting_tap_device d;
  d.h_ = fd_handle(r, o->fd);
  d.mtu_ = o->mtu;
  d.mac_ = mac;
  d.state_ = new state(tx_queue == 0 ? 1 : tx_queue);
  d.stats_ = &d.state_->stats;
  return d;
}

segmenting_tap_device::segmenting_tap_device(segmenting_tap_device&& o) noexcept
    : h_(std::move(o.h_)), mac_(o.mac_), mtu_(o.mtu_), state_(std::exchange(o.state_, nullptr)),
      stats_(std::exchange(o.stats_, nullptr)) {}

segmenting_tap_device& segmenting_tap_device::operator=(segmenting_tap_device&& o) noexcept {
  if (this != &o) {
    this->~segmenting_tap_device();
    new (this) segmenting_tap_device(std::move(o));
  }
  return *this;
}

segmenting_tap_device::~segmenting_tap_device() {
  if (!state_)
    return;
  ring& r = h_.owner();
  h_.close();
  // In-flight writes reference their records; wait for them before freeing them.
  while (state_->in_flight)
    r.wait(time::instant::max());
  delete state_;
}

bool segmenting_tap_device::has_room(std::size_t frames) const noexcept {
  return state_->failed || state_->in_flight + frames <= state_->most;
}

io::completion<std::size_t> segmenting_tap_device::receive_awaiter::await_resume() {
  auto c = inner_.await_resume();
  if (read_failed_device(c))
    state_->failed = true;
  if (!c.status)
    return io::packet_received(std::move(c));
  if (*c.status < vnet_header) { // no header: nothing to hand on
    ++state_->stats.rx_short;
    io::raise_packet_failure(io::error::io_failure); // the lease goes back as `c` unwinds
  }
  c.buffer.trim_front(vnet_header);
  return {*c.status - vnet_header, std::move(c.buffer)};
}

io::outcome<void> segmenting_tap_device::send(vtr::lease frame, std::uint32_t segment_size) {
  ring& r = h_.owner();
  const auto f = frame.bytes();
  if (segment_size ? f.empty() || f.size() > max_segmented_frame : !io::frame_fits(mtu_, f))
    vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
  std::byte hdr[vnet_header]{};
  bool csum = false;
  if (segment_size != 0) {
    if (!gso_header(hdr, f, segment_size))
      vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
  } else {
    csum = mark_checksum(hdr, f);
  }
  state& st = *state_;
  if (st.failed)
    vtr::raise<vtr::io_failure>(io::error::io_failure);
  if (!st.free) {
    ++st.stats.tx_dropped;
    return std::unexpected(io::error::no_buffer_space);
  }
  auto& table = r.table();
  auto* s = table.allocate();
  if (!s) {
    ++st.stats.tx_dropped;
    return std::unexpected(io::error::no_buffer_space);
  }
  ::io_uring_sqe* e = r.sqe();
  if (!e) {
    table.release(*s);
    ++st.stats.tx_dropped;
    return std::unexpected(io::error::no_buffer_space);
  }
  state::record* rec = std::exchange(st.free, st.free->next_free);
  std::memcpy(rec->hdr, hdr, vnet_header);
  s->buffer = std::move(frame);
  const auto b = s->buffer.bytes();
  rec->iov[0] = {rec->hdr, vnet_header};
  rec->iov[1] = {b.data(), b.size()};
  e->opcode = IORING_OP_WRITEV;
  e->fd = h_.fd();
  e->addr = reinterpret_cast<std::uint64_t>(rec->iov);
  e->len = 2;
  e->off = ~std::uint64_t{0};
  e->user_data = table.id_of(*s).pack();
  s->payload.on_terminal = [](void* ctx, std::int64_t res) noexcept {
    auto* rc = static_cast<state::record*>(ctx);
    state& o = *rc->owner;
    --o.in_flight;
    rc->next_free = o.free;
    o.free = rc;
    if (res < 0)
      ++o.stats.tx_errors;
    o.failed = o.failed || interface_gone(res);
  };
  s->payload.ctx = rec;
  ++st.in_flight;
  ++st.stats.tx_frames;
  if (segment_size != 0)
    ++st.stats.tx_segmented;
  else if (csum)
    ++st.stats.tx_csum_offloaded;
  table.abandon(*s); // fire and forget, as tap_device's
  return {};
}

} // namespace vtr::uring
