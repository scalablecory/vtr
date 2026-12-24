// What a connection of the order desk takes from memory: its coroutine's frame, and what the
// port keeps for each operation under way.
#include <cstdio>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace io = vtr::io;
namespace iocp = vtr::iocp;

namespace {

using frames = vtr::testing::counting_frames;
constexpr int rounds = 1000;

// guide: echo
// Sends back what it gets. Both waits are the port's, so this one frame is all it takes.
vtr::task<void> echo(std::allocator_arg_t, frames&, iocp::tcp_stream stream,
                     vtr::buffer_pool& buffers) {
  for (;;) {
    vtr::lease buffer = buffers.try_acquire();
    if (!buffer)
      co_return; // out of memory
    auto got = co_await stream.read(std::move(buffer));
    if (!got.status || *got.status == 0)
      co_return;
    auto sent = co_await stream.write(std::move(got.buffer));
    if (!sent.status)
      co_return;
  }
}
// guide: end

vtr::task<void> serve(vtr::exec::executor& loop, iocp::tcp_listener& door, frames& counted,
                      vtr::buffer_pool& buffers) {
  auto stream = co_await door.accept();
  if (stream)
    loop.spawn(echo(std::allocator_arg, counted, std::move(*stream), buffers));
}

vtr::task<void> ask(iocp::port& port, io::ipv4_endpoint at, vtr::buffer_pool& buffers) {
  auto stream = co_await iocp::connect(port, at);
  if (!stream)
    co_return;
  for (int i = 0; i < rounds; ++i) {
    vtr::lease question = buffers.try_acquire();
    question.append(64);
    (void)co_await stream->write(std::move(question));
    (void)co_await stream->read(buffers.try_acquire());
  }
}

} // namespace

int main() {
  iocp::port port;
  iocp::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> buffers{2048};
  frames counted;
  auto door = iocp::tcp_listener::listen(port, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  loop.spawn(serve(loop, door, counted, buffers));
  vtr::exec::run(loop, ask(port, door.local_endpoint(), buffers), port);
  vtr::exec::drain(loop, port);

  std::printf("a stream:               %4zu bytes\n", sizeof(iocp::tcp_stream));
  std::printf("the echo's frame:       %4zu bytes\n", counted.largest);
  std::printf("frames for %d rounds: %4zu\n", rounds, counted.allocations);
  std::printf("an operation under way: %4zu bytes\n", sizeof(iocp::op_slot));
}
