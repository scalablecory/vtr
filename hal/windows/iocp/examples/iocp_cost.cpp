// What a connection of the order desk takes from memory: its coroutine's frame, and what the
// port keeps for each operation under way.
#include <cstdio>
#include <vtr/core/failure.hpp>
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
  try {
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
  } catch (const vtr::failure&) { // the other end broke off
  }
}
// guide: end

// The same, with a coroutine of its own for each round, as `hear` and `say` are.
vtr::task<bool> round(std::allocator_arg_t, frames&, iocp::tcp_stream& stream,
                      vtr::buffer_pool& buffers) {
  vtr::lease buffer = buffers.try_acquire();
  if (!buffer)
    co_return false;
  auto got = co_await stream.read(std::move(buffer));
  if (!got.status || *got.status == 0)
    co_return false;
  auto sent = co_await stream.write(std::move(got.buffer));
  co_return sent.status.has_value();
}
vtr::task<void> echo_in_two(std::allocator_arg_t, frames& counted, iocp::tcp_stream stream,
                            vtr::buffer_pool& buffers) {
  try {
    while (co_await round(std::allocator_arg, counted, stream, buffers)) {
    }
  } catch (const vtr::failure&) {
  }
}

// One client for each of the two.
vtr::task<void> serve(vtr::exec::executor& loop, iocp::tcp_listener& door, frames& counted,
                      frames& in_two, vtr::buffer_pool& buffers) {
  auto first = co_await door.accept();
  if (first)
    loop.spawn(echo(std::allocator_arg, counted, std::move(*first), buffers));
  auto second = co_await door.accept();
  if (second)
    loop.spawn(echo_in_two(std::allocator_arg, in_two, std::move(*second), buffers));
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
  frames counted, in_two;
  auto door = iocp::tcp_listener::listen(port, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  loop.spawn(serve(loop, door, counted, in_two, buffers));
  vtr::exec::run(loop, ask(port, door.local_endpoint(), buffers), port);
  vtr::exec::run(loop, ask(port, door.local_endpoint(), buffers), port);
  vtr::exec::drain(loop, port);

  std::printf("a stream:                %4zu bytes\n", sizeof(iocp::tcp_stream));
  std::printf("an operation under way:  %4zu bytes\n", sizeof(iocp::op_slot));
  std::printf("the echo, %d rounds:   %zu frame(s), the largest %zu bytes\n", rounds,
              counted.allocations, counted.largest);
  std::printf("the same in two parts:   %zu frame(s), the largest %zu bytes\n", in_two.allocations,
              in_two.largest);
}
