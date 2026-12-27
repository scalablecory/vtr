// What the desk's network card costs beside a plain read or write of a TAP device: a frame to
// Linux, a frame from it, and a look at the cable. The program makes its devices in a user and
// network namespace of its own, so it needs no rights and changes nothing outside.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <linux/if_packet.h>
#include <linux/if_tun.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/desk/network_card.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/uring/ring.hpp>

namespace {

using namespace vtr;

constexpr std::size_t frame_bytes = 1514;
constexpr const char* plain = "tap0"; // the program has it open itself
constexpr const char* carded = "tap1";

// Opens the TAP device, which is made and up then, and stays when it is closed; -1 when Linux
// gives none.
int make_device(int by, const char* name) {
  const int device = ::open("/dev/net/tun", O_RDWR | O_CLOEXEC);
  ::ifreq request{};
  std::strcpy(request.ifr_name, name);
  request.ifr_flags = IFF_TAP | IFF_NO_PI;
  if (device < 0 || ::ioctl(device, TUNSETIFF, &request) != 0 ||
      ::ioctl(device, TUNSETPERSIST, 1) != 0)
    return -1;
  request.ifr_flags = IFF_UP;
  return ::ioctl(by, SIOCSIFFLAGS, &request) == 0 ? device : -1;
}

// To nobody, of a protocol that nobody speaks (IEEE 802's local experimental one).
std::vector<std::byte> make_frame() {
  std::vector<std::byte> frame(frame_bytes);
  frame[0] = frame[6] = std::byte{2};
  frame[12] = std::byte{0x88};
  frame[13] = std::byte{0xb5};
  return frame;
}

struct lab {
  int linux_side; // sends as Linux does, to either device
  int device;     // tap0
  uring::ring ring;
  desk::network_card card; // of tap1
  fixed_buffer_pool<2048, 4> pool;
  std::vector<std::byte> frame = make_frame();

  lab(int by, int opened) : linux_side(by), device(opened), card(started(ring), carded) {}
  static uring::ring& started(uring::ring& ring) {
    if (!ring.init())
      std::abort();
    return ring;
  }
  void send_to(const char* name) const {
    static thread_local ::sockaddr_ll at{};
    at.sll_family = AF_PACKET;
    at.sll_protocol = htons(ETH_P_ALL);
    at.sll_ifindex = name == plain ? plain_index : carded_index;
    at.sll_halen = 6;
    if (::sendto(linux_side, frame.data(), frame.size(), 0,
                 reinterpret_cast<const ::sockaddr*>(&at), sizeof at) < 0)
      std::abort();
  }

private:
  int plain_index = static_cast<int>(::if_nametoindex(plain));
  int carded_index = static_cast<int>(::if_nametoindex(carded));
};
lab* on = nullptr; // main's

std::uint64_t seen = 0; // the frames that receive_all has had

task<void> receive_all(std::uint64_t n) {
  while (seen < n) {
    const auto got = co_await on->card.receive(on->pool.try_acquire());
    if (got.status && got.buffer.size() == frame_bytes) // what Linux says by itself is shorter
      ++seen;
  }
}

} // namespace

BENCHMARK("desk-board: 1514 bytes to Linux, a plain write", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    if (::write(on->device, on->frame.data(), frame_bytes) != frame_bytes)
      std::abort();
}
BENCHMARK("desk-board: 1514 bytes to Linux, try_transmit", n) {
  const std::uint64_t before = on->card.stats().sent;
  for (std::uint64_t i = 0; i < n; ++i) {
    lease out = on->pool.try_acquire();
    out.append(on->frame);
    if (!on->card.try_transmit(std::move(out)))
      std::abort();
  }
  if (on->card.stats().sent - before != n)
    std::abort();
}
BENCHMARK("desk-board: 1514 bytes from Linux, a plain read", n) {
  std::vector<std::byte> into(65536);
  for (std::uint64_t i = 0; i < n; ++i) {
    on->send_to(plain);
    while (::read(on->device, into.data(), into.size()) != frame_bytes) {
    }
  }
}
BENCHMARK("desk-board: 1514 bytes from Linux, receive", n) {
  seen = 0;
  const task<void> work = receive_all(n);
  work.handle().resume();
  for (std::uint64_t i = 0; i < n; ++i) {
    on->send_to(carded);
    while (seen == i)
      on->ring.wait(uring::monotonic_clock{}.now() + time::seconds(1));
  }
}
BENCHMARK("desk-board: a look at the cable, link_changed", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(on->card.link_changed());
}

int main(int argc, char** argv) {
  const bool alone = ::unshare(CLONE_NEWUSER | CLONE_NEWNET) == 0;
  const int linux_side = ::socket(AF_PACKET, SOCK_RAW | SOCK_CLOEXEC, 0);
  const int device = alone ? make_device(linux_side, plain) : -1;
  const int first = device < 0 ? -1 : make_device(linux_side, carded);
  if (first < 0) {
    std::puts("this system gives no TAP device in a namespace: nothing is measured");
    return 0;
  }
  ::close(first); // the card's now
  lab here(linux_side, device);
  on = &here;
  return bench::main(argc, argv);
}
