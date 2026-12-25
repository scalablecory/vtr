// Two hundred visitors at once, on one thread: an echo server and its clients over TCP on
// this machine, every read, write, accept and connect through one io_uring. At the end it
// says how many operations went through the ring and how many entries to the kernel
// (io_uring_enter) they took; opening and closing a socket are system calls of their own.
#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/io/within.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/net.hpp>

namespace io = vtr::io;
namespace uring = vtr::uring;

namespace {

constexpr int visitors = 200;
int answered = 0;

// Sends back whatever comes, until the visitor hangs up.
vtr::task<void> echo(uring::tcp_stream stream, vtr::buffer_pool& buffers) {
  try {
    for (;;) {
      vtr::lease got = buffers.try_acquire();
      if (got.empty())
        co_return; // no memory: hang up
      auto read = co_await stream.read(std::move(got));
      if (!read.status || *read.status == 0)
        co_return;
      auto sent = co_await io::write_all(stream, std::move(read.buffer));
      if (!sent.status)
        co_return;
    }
  } catch (const vtr::failure&) { // a reset, or a socket that failed: this visitor only
  }
}

// Gives each visitor a task of its own, until the listener is closed.
vtr::task<void> serve(vtr::exec::executor& loop, uring::tcp_listener& listener,
                      vtr::buffer_pool& buffers) {
  for (;;) {
    auto stream = co_await listener.accept();
    if (!stream) {
      if (stream.error() == io::error::closed)
        co_return;
      // No descriptor or memory free now: wait before the next accept, so it is no spin.
      co_await io::pause_until(loop, loop.now() + vtr::time::milliseconds(10), {});
      continue;
    }
    try {
      (void)loop.spawn(echo(std::move(*stream), buffers)); // false: no memory, hung up
    } catch (const vtr::out_of_space&) { // no memory for echo's frame: hung up as well
    }
  }
}

// One visitor: connects, says its number and reads it back. True when it came back.
vtr::task<bool> heard_back(uring::ring& ring, io::ipv4_endpoint at, vtr::buffer_pool& buffers,
                           int number, io::cancel_token stop) {
  auto stream = co_await uring::connect(ring, at, stop);
  vtr::lease line = buffers.try_acquire();
  if (!stream || line.empty())
    co_return false;
  char text[16];
  const int n = std::snprintf(text, sizeof text, "%d\n", number);
  line.append({text, static_cast<std::size_t>(n)});
  auto sent = co_await io::write_all(*stream, std::move(line), stop);
  if (!sent.status)
    co_return false; // canceled, or no memory for the write
  vtr::lease back = buffers.try_acquire();
  while (!back.empty() && back.size() < static_cast<std::uint32_t>(n)) {
    auto read = co_await stream->read(std::move(back), stop);
    back = std::move(read.buffer);
    if (!read.status || *read.status == 0)
      break;
  }
  co_return back.size() == static_cast<std::uint32_t>(n);
}

int still_visiting = 0; // visits not ended yet; the last to end closes the listener

// A visit, with a second to come back in; then, if it is the last, the server's end.
vtr::task<void> visit(vtr::exec::executor& loop, uring::ring& ring, uring::tcp_listener& listener,
                      vtr::buffer_pool& buffers, int number) {
  try {
    const bool heard = co_await io::within(loop, vtr::time::seconds(1), [&](io::cancel_token stop) {
      return heard_back(ring, listener.local_endpoint(), buffers, number, stop);
    });
    answered += heard ? 1 : 0;
  } catch (const vtr::failure& f) { // a reset, or no descriptor for its socket
    std::printf("visitor %d: %s\n", number, f.what());
  }
  if (--still_visiting == 0)
    listener.close(); // the server's accept then ends closed
}

// All the visitors at once, one task each, and the server beside them.
vtr::task<void> visit_all(vtr::exec::executor& loop, uring::ring& ring,
                          uring::tcp_listener& listener, vtr::buffer_pool& buffers) {
  for (int i = 0; i < visitors; ++i) {
    try {
      still_visiting += loop.spawn(visit(loop, ring, listener, buffers, i)) ? 1 : 0;
    } catch (const vtr::out_of_space&) { // no memory for this visitor: the others go on
    }
  }
  if (still_visiting == 0)
    co_return;
  co_await serve(loop, listener, buffers);
}

} // namespace

int main() {
  uring::ring ring;
  if (const auto ready = ring.init(); !ready) { // an old kernel, or io_uring forbidden here
    std::printf("no io_uring here: %s\n", io::to_string(ready.error()).data());
    return 1;
  }
  uring::tcp_listener listener;
  try {
    listener = uring::tcp_listener::listen(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0},
                                           visitors);
  } catch (const vtr::failure& f) {
    std::printf("cannot listen: %s\n", f.what());
    return 1;
  }
  uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> buffers{512};
  vtr::exec::run(loop, visit_all(loop, ring, listener, buffers), ring);
  vtr::exec::drain(loop, ring); // the echoes and visits still running
  std::printf("%d of %d visitors heard their number back, on one thread\n", answered, visitors);
  const auto& stats = ring.stats();
  std::printf("%llu ring operations in %llu entries to the kernel\n",
              static_cast<unsigned long long>(stats.sqes),
              static_cast<unsigned long long>(stats.enters));
  std::printf("fewer entries than operations: %s\n", stats.enters < stats.sqes ? "yes" : "no");
}
