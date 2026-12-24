// A hundred packets at once, at sockets with room for more or fewer of them, and at an
// ordinary socket.
#define NOMINMAX // or Windows makes a macro of `max`, and vtr's headers do not compile
#include <winsock2.h>

#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/rio/datagram.hpp>

namespace io = vtr::io;
namespace iocp = vtr::iocp;
namespace rio = vtr::rio;

namespace {

constexpr io::ipv4_endpoint this_machine{io::ipv4_address::from_octets(127, 0, 0, 1), 0};
constexpr int burst = 100;

vtr::task<void> send_one(iocp::udp_socket& from, io::ipv4_endpoint to, vtr::buffer_pool& packets) {
  vtr::lease packet = packets.try_acquire();
  packet.append(200);
  (void)co_await from.send_to(std::move(packet), to);
}

// Sends the burst before the loop turns, then counts what `to` has.
template <class Socket>
vtr::task<int> arrived(vtr::exec::executor& loop, iocp::udp_socket& from, Socket& to,
                       vtr::buffer_pool& packets) {
  for (int i = 0; i < burst; ++i)
    loop.spawn(send_one(from, to.local_endpoint(), packets));
  io::cancel_source late;
  const vtr::exec::executor::deadline enough(loop, late, loop.now() + vtr::time::milliseconds(200));
  int count = 0;
  for (;;) {
    const auto got = co_await to.receive_from(packets.try_acquire(), late.token());
    if (!got.status)
      co_return count;
    ++count;
  }
}

vtr::task<void> compare(vtr::exec::executor& loop, iocp::port& port, rio::engine& engine) {
  vtr::paged_buffer_pool<> packets{256};
  auto from = iocp::udp_socket::bind(port, this_machine);
  // guide: depth
  for (const std::uint32_t receives : {10u, 50u, 128u}) {
    auto to = rio::udp_socket::bind(
        engine, this_machine,
        {.receives = receives, .receive_size = 256, .sends = 1, .send_size = 256});
    const int count = co_await arrived(loop, from, to, packets);
    std::printf("%3u receives: %3d of %d arrived, ran dry %d time(s), %6zu bytes locked\n",
                receives, count, burst, static_cast<int>(to.stats().dry), to.locked_bytes());
  }
  // guide: end
  // guide: room
  auto ordinary = iocp::udp_socket::bind(port, this_machine);
  const int room = 4 << 20; // bytes
  if (::setsockopt(static_cast<SOCKET>(ordinary.socket()), SOL_SOCKET, SO_RCVBUF,
                   reinterpret_cast<const char*>(&room), sizeof room) != 0)
    std::puts("the buffer stays as it is");
  // guide: end
  const int count = co_await arrived(loop, from, ordinary, packets);
  std::printf("iocp's socket: %3d of %d arrived\n", count, burst);
}

} // namespace

int main() {
  iocp::port port;
  iocp::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  rio::engine engine(port, {.buffer_size = 0, .close_wait = vtr::time::seconds(1)});
  vtr::exec::run(loop, compare(loop, port, engine), port);
  vtr::exec::drain(loop, port);
}
