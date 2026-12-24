// What a server that answers each packet takes from memory.
#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/rio/datagram.hpp>

namespace io = vtr::io;
namespace iocp = vtr::iocp;
namespace rio = vtr::rio;

namespace {

using frames = vtr::testing::counting_frames;
constexpr io::ipv4_endpoint this_machine{io::ipv4_address::from_octets(127, 0, 0, 1), 0};
constexpr int rounds = 1000;

// guide: answer
// Answers each packet with its own bytes, for `rounds` packets.
vtr::task<void> answer(std::allocator_arg_t, frames&, vtr::exec::executor& loop,
                       rio::udp_socket& socket, vtr::buffer_pool& packets) {
  for (int i = 0; i < rounds; ++i) {
    bool failed = true;
    try {
      if (vtr::lease packet = packets.try_acquire()) {
        auto got = co_await socket.receive_from(std::move(packet));
        failed = false;
        if (got.status)
          (void)co_await socket.send_to(std::move(got.buffer), got.status->source);
      }
    } catch (const vtr::failure& e) { // the next packet is another chance
      std::printf("the server: %s\n", e.what());
    }
    if (failed) // to receive: never ask again at once
      (void)co_await loop.sleep_for(vtr::time::milliseconds(10));
  }
}
// guide: end

vtr::task<void> ask(iocp::port& port, io::ipv4_endpoint server, vtr::buffer_pool& packets) {
  auto socket = iocp::udp_socket::bind(port, this_machine);
  for (int i = 0; i < rounds; ++i) {
    vtr::lease question = packets.try_acquire();
    question.append(64);
    (void)co_await socket.send_to(std::move(question), server);
    (void)co_await socket.receive_from(packets.try_acquire());
  }
}

} // namespace

int main() {
  iocp::port port;
  iocp::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> packets{256};
  rio::engine engine(port, {.buffer_size = 0, .close_wait = vtr::time::seconds(1)});
  auto socket = rio::udp_socket::bind(
      engine, this_machine, {.receives = 128, .receive_size = 256, .sends = 32, .send_size = 256});
  frames counted;
  loop.spawn(answer(std::allocator_arg, counted, loop, socket, packets));
  vtr::exec::run(loop, ask(port, socket.local_endpoint(), packets), port);
  vtr::exec::drain(loop, port);

  std::printf("the server, %d rounds: %zu frame(s), the largest %zu bytes\n", rounds,
              counted.allocations, counted.largest);
  std::printf("the socket object:       %zu bytes\n", sizeof socket);
  std::printf("locked in RAM for it:    %zu bytes\n", socket.locked_bytes());
}
