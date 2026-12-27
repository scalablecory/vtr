// What the tests of a desk's card and board share: the device desk0 of the network namespace that
// tools/netns/run_in_netns.py makes, Linux's end of its cable, and a ring that is driven until a
// task has ended.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <linux/if_packet.h>
#include <linux/if_tun.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <poll.h>
#include <span>
#include <string>
#include <string_view>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>
#include <vector>
#include <vtr/core/panic.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/desk/network_card.hpp>
#include <vtr/io/testing/packet_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>
#include <vtr/uring/ring.hpp>

namespace desk_lab {

using namespace vtr;

inline constexpr const char* device = "desk0";

inline void shell(const std::string& line) {
  if (std::system(line.c_str()) != 0) {
    std::fprintf(stderr, "failed: %s\n", line.c_str());
    std::abort();
  }
}
// As tools/netns/run_in_netns.py makes it: it stays when nobody has it open, sends nothing of its
// own, and is up.
inline void make_device() {
  shell("ip tuntap add dev desk0 mode tap");
  shell("echo 1 > /proc/sys/net/ipv6/conf/desk0/disable_ipv6");
  shell("ip link set desk0 up");
}
inline void delete_device() { shell("ip link del desk0"); }

inline time::instant now() { return uring::monotonic_clock{}.now(); }

// Turns the ring for so long.
inline void turn(uring::ring& ring, time::duration span) {
  const time::instant end = now() + span;
  while (now() < end) {
    ring.wait(std::min(end, now() + time::milliseconds(5)));
    ring.poll();
  }
}
// Turns it until `holds()`; false when that takes longer than `within`.
template <class Condition>
bool turn_until(uring::ring& ring, Condition holds, time::duration within = time::seconds(3)) {
  const time::instant end = now() + within;
  while (!holds()) {
    if (now() > end)
      return false;
    ring.wait(now() + time::milliseconds(5));
  }
  return true;
}

// Another program that has the device open, as far as Linux can tell.
class other_program {
public:
  other_program() : tun_(::open("/dev/net/tun", O_RDWR | O_CLOEXEC)) {
    ::ifreq asked{};
    std::strcpy(asked.ifr_name, device);
    asked.ifr_flags = IFF_TAP | IFF_NO_PI;
    VTR_ASSERT(::ioctl(tun_, TUNSETIFF, &asked) == 0);
  }
  other_program(const other_program&) = delete;
  other_program& operator=(const other_program&) = delete;
  ~other_program() { ::close(tun_); }
  int tun() const { return tun_; }

private:
  int tun_;
};

// What a card tells, line by line.
struct listener {
  std::vector<std::string> lines;
  static void hear(void* self, std::string_view line) noexcept {
    static_cast<listener*>(self)->lines.emplace_back(line);
  }
  desk::card_options options() { return {.tell = &hear, .teller = this}; }
};

// Linux's end of the cable: frames as they are, by a packet socket.
class far_end {
public:
  far_end() : raw_(::socket(AF_PACKET, SOCK_RAW | SOCK_CLOEXEC, htons(ETH_P_ALL))) {
    VTR_ASSERT(raw_ >= 0);
    ::sockaddr_ll at = here();
    at.sll_protocol = htons(ETH_P_ALL);
    VTR_ASSERT(::bind(raw_, reinterpret_cast<::sockaddr*>(&at), sizeof at) == 0);
  }
  far_end(const far_end&) = delete;
  far_end& operator=(const far_end&) = delete;
  ~far_end() { ::close(raw_); }

  // Sends a frame of `payload` bytes, the first of which is `mark` and each other one more.
  void send(std::uint8_t mark, std::size_t payload = 60) const {
    std::vector<std::byte> frame(14 + payload);
    io::testing::packet_cases::make_frame(frame, peer, payload, mark);
    send(frame);
  }
  void send(std::span<const std::byte> frame) const {
    ::sockaddr_ll to = here();
    to.sll_halen = 6;
    std::memcpy(to.sll_addr, frame.data(), 6);
    VTR_ASSERT(::sendto(raw_, frame.data(), frame.size(), 0, reinterpret_cast<::sockaddr*>(&to),
                        sizeof to) == static_cast<ssize_t>(frame.size()));
  }
  // The next frame from `sender`, waited for 200 ms; 0 when there is none.
  std::size_t next(std::span<std::byte> out, const io::mac_address& sender) const {
    for (int i = 0; i < 20; ++i) {
      ::pollfd ready{raw_, POLLIN, 0};
      if (::poll(&ready, 1, 10) <= 0)
        continue;
      ::sockaddr_ll from{};
      const std::size_t n = receive_retagged(out, from);
      if (n > 0 && from.sll_pkttype != PACKET_OUTGOING &&
          std::memcmp(out.data() + 6, sender.bytes.data(), 6) == 0)
        return n;
    }
    return 0;
  }

private:
  static constexpr io::mac_address peer{{0x02, 0, 0, 0, 0, 0x99}};
  static ::sockaddr_ll here() {
    ::sockaddr_ll at{};
    at.sll_family = AF_PACKET;
    at.sll_ifindex = static_cast<int>(::if_nametoindex(device));
    return at;
  }
  // A frame with the VLAN tag that Linux took off before the socket saw it put back.
  std::size_t receive_retagged(std::span<std::byte> out, ::sockaddr_ll& from) const {
    ::iovec room{out.data(), out.size() - 4};
    alignas(::cmsghdr) std::array<unsigned char, CMSG_SPACE(sizeof(::tpacket_auxdata))> control;
    const int on = 1;
    ::setsockopt(raw_, SOL_PACKET, PACKET_AUXDATA, &on, sizeof on);
    ::msghdr asked{};
    asked.msg_name = &from;
    asked.msg_namelen = sizeof from;
    asked.msg_iov = &room;
    asked.msg_iovlen = 1;
    asked.msg_control = control.data();
    asked.msg_controllen = control.size();
    const ssize_t got = ::recvmsg(raw_, &asked, 0);
    if (got < 12)
      return 0;
    auto n = static_cast<std::size_t>(got);
    const ::cmsghdr* const said = CMSG_FIRSTHDR(&asked);
    if (said == nullptr || said->cmsg_type != PACKET_AUXDATA)
      return n;
    ::tpacket_auxdata more;
    std::memcpy(&more, CMSG_DATA(said), sizeof more);
    if ((more.tp_status & TP_STATUS_VLAN_VALID) == 0)
      return n;
    std::memmove(out.data() + 16, out.data() + 12, n - 12);
    out[12] = std::byte{0x81};
    out[13] = std::byte{0x00};
    out[14] = std::byte(static_cast<unsigned char>(more.tp_vlan_tci >> 8));
    out[15] = std::byte(static_cast<unsigned char>(more.tp_vlan_tci));
    return n + 4;
  }

  int raw_;
};

// One receive, begun at once, and how it ended.
struct one_receive {
  fixed_buffer_pool<2048, 4> pool;
  bool over = false;
  io::outcome<std::size_t> status{std::unexpected(io::error::closed)};
  std::uint8_t mark = 0; // of the frame
  io::cancel_source stop;
  task<void> work;

  explicit one_receive(desk::network_card& card) : work(run(*this, card)) {
    work.handle().resume();
  }

private:
  static task<void> run(one_receive& self, desk::network_card& card) {
    auto got = co_await card.receive(self.pool.try_acquire(), self.stop.token());
    self.status = got.status;
    if (got.status)
      self.mark = std::to_integer<std::uint8_t>(got.buffer.bytes()[14]);
    self.over = true;
  }
};

// A card on desk0, with a ring of its own.
struct desk_card {
  uring::ring ring;
  listener said;
  desk::network_card card;
  fixed_buffer_pool<2048, 8> pool;

  desk_card() : card(started(ring), device, said.options()) {}
  static uring::ring& started(uring::ring& ring) {
    VTR_ASSERT(ring.init().has_value());
    return ring;
  }
  // Sends a frame that begins with `mark`.
  io::outcome<void> send(std::uint8_t mark, std::size_t payload = 60) {
    lease out = pool.try_acquire();
    out.commit(static_cast<std::uint32_t>(
        io::testing::packet_cases::make_frame(out.spare(), card.mac(), payload, mark)));
    return card.try_transmit(std::move(out));
  }
  bool until(auto holds, time::duration within = time::seconds(3)) {
    return turn_until(ring, holds, within);
  }
};

} // namespace desk_lab
