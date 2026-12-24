// Collects measurements that come over UDP, with one coroutine that receives, and shows what
// happens to a burst while the program is busy with something else.
#define NOMINMAX // or Windows makes a macro of `max`, and vtr's headers do not compile
#include <winsock2.h>

#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace io = vtr::io;
namespace iocp = vtr::iocp;

namespace {

constexpr io::ipv4_endpoint this_machine{io::ipv4_address::from_octets(127, 0, 0, 1), 0};
constexpr int burst = 500;

// guide: collect
struct collector {
  vtr::exec::executor& loop;
  iocp::udp_socket socket;
  vtr::paged_buffer_pool<> packets{2'048};
  int arrived = 0;

  // One coroutine receives, however many packets come. The next ones wait in the socket's
  // buffer, not here.
  vtr::task<void> listen(io::cancel_token stop) {
    while (!stop.requested()) {
      bool failed = true;
      try {
        if (vtr::lease packet = packets.try_acquire()) {
          const auto got = co_await socket.receive_from(std::move(packet), stop);
          failed = false;
          if (got.status)
            ++arrived; // got.buffer.bytes() came from got.status->source
        }
      } catch (const vtr::failure& e) {
        std::printf("a packet: %s\n", e.what());
      }
      if (failed) // never ask again at once
        (void)co_await loop.sleep_for(vtr::time::milliseconds(10), stop);
    }
  }

  // Room for the packets that come while the thread does something else.
  bool make_room(int bytes) {
    return ::setsockopt(static_cast<SOCKET>(socket.socket()), SOL_SOCKET, SO_RCVBUF,
                        reinterpret_cast<const char*>(&bytes), sizeof bytes) == 0;
  }
};
// guide: end

vtr::task<void> send_one(iocp::udp_socket& sensor, io::ipv4_endpoint to,
                         vtr::buffer_pool& packets) {
  vtr::lease packet = packets.try_acquire();
  packet.append(1'000);
  (void)co_await sensor.send_to(std::move(packet), to);
}

// All of the burst is sent before the loop turns, as if the program were busy meanwhile.
vtr::task<void> try_burst(iocp::port& port, collector& c, const char* name) {
  auto sensor = iocp::udp_socket::bind(port, this_machine);
  vtr::paged_buffer_pool<> packets{2'048};
  for (int i = 0; i < burst; ++i)
    c.loop.spawn(send_one(sensor, c.socket.local_endpoint(), packets));
  (void)co_await c.loop.sleep_for(vtr::time::milliseconds(100));
  std::printf("%s: %s\n", name, c.arrived == burst ? "all arrived" : "some are lost");
}

vtr::task<void> show(vtr::exec::executor& loop, iocp::port& port) {
  for (const bool large : {false, true}) {
    collector c{loop, iocp::udp_socket::bind(port, this_machine)};
    if (large && !c.make_room(4 << 20))
      std::puts("the buffer stays as it is");
    io::cancel_source stop;
    loop.spawn(c.listen(stop.token()));
    co_await try_burst(port, c, large ? "room for 4 MiB" : "Windows' own buffer");
    stop.request_cancel();
    (void)co_await loop.sleep_for(vtr::time::milliseconds(20)); // until `listen` has ended
  }
}

} // namespace

int main() {
  iocp::port port;
  iocp::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::exec::run(loop, show(loop, port), port);
  vtr::exec::drain(loop, port);
}
