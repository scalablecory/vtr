// A greeting over TCP on this machine: a server greets three visitors by name, through
// io_uring, each visit in a task of its own. The protocol (greet.hpp) is written for any
// byte stream.
#include "greet.hpp"

#include <array>
#include <cstdio>
#include <string>
#include <string_view>
#include <tuple>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/net.hpp>

namespace {

// One visit; a failed connection ends this visit only.
vtr::task<void> welcome(vtr::uring::tcp_stream visitor, vtr::buffer_pool& buffers) {
  try {
    const visit_end end = co_await greet(visitor, buffers);
    std::printf("server: %s\n", describe(end).data());
  } catch (const vtr::failure& f) {
    std::printf("server: the visit failed: %s\n", f.what());
  }
}

// Takes each visitor into a task of its own, so that a slow one holds up no other, until
// the listener is closed.
vtr::task<void> serve(vtr::exec::executor& loop, vtr::uring::tcp_listener& listener,
                      vtr::buffer_pool& buffers) {
  for (;;) {
    auto visitor = co_await listener.accept();
    if (!visitor) {
      if (visitor.error() == io::error::closed)
        co_return;
      // Out of descriptors or memory: wait before the next accept, so a failure is no spin.
      co_await io::pause_until(loop, loop.now() + vtr::time::milliseconds(100), {});
      continue;
    }
    if (!loop.spawn(welcome(std::move(*visitor), buffers)))
      std::printf("server: no memory for a visit: hung up\n");
  }
}

// Says its name, then reads what comes back until the server hangs up.
vtr::task<std::string> visit(vtr::uring::ring& ring, io::ipv4_endpoint server,
                             vtr::buffer_pool& buffers, std::string_view name) {
  try {
    auto connected = co_await vtr::uring::connect(ring, server);
    if (!connected)
      co_return "no connection";
    vtr::lease line = buffers.try_acquire();
    if (line.empty())
      co_return "no memory";
    line.append(name);
    line.append("\n");
    auto sent = co_await io::write_all(*connected, std::move(line));
    if (!sent.status)
      co_return "not sent";
    vtr::lease answer = buffers.try_acquire();
    while (!answer.empty() && answer.tailroom() > 0) {
      auto read = co_await connected->read(std::move(answer));
      answer = std::move(read.buffer);
      if (!read.status || *read.status == 0)
        break;
    }
    co_return std::string(reinterpret_cast<const char*>(answer.bytes().data()), answer.size());
  } catch (const vtr::failure& f) {
    co_return f.what();
  }
}

// The three visitors at once; when they have all gone, the server closes.
vtr::task<void> guests(vtr::uring::ring& ring, vtr::uring::tcp_listener& listener,
                       vtr::buffer_pool& buffers, std::array<std::string, 3>& heard) {
  const io::ipv4_endpoint at = listener.local_endpoint();
  std::tie(heard[0], heard[1], heard[2]) =
      co_await vtr::when_all(visit(ring, at, buffers, "Ada"), visit(ring, at, buffers, "Grace"),
                             visit(ring, at, buffers, "Edsger"));
  listener.close(); // the server's accept then ends closed
}

vtr::task<void> afternoon(vtr::exec::executor& loop, vtr::uring::ring& ring,
                          vtr::uring::tcp_listener& listener, vtr::buffer_pool& buffers,
                          std::array<std::string, 3>& heard) {
  try {
    co_await vtr::when_all(serve(loop, listener, buffers), guests(ring, listener, buffers, heard));
  } catch (const vtr::failure& f) { // the listener itself failed, or no memory for a frame
    std::printf("the server failed: %s\n", f.what());
  }
}

} // namespace

int main() {
  vtr::uring::ring ring;
  if (const auto ready = ring.init(); !ready) { // an old kernel, or io_uring forbidden here
    std::printf("no io_uring here: %s\n", io::to_string(ready.error()).data());
    return 1;
  }
  vtr::uring::tcp_listener listener;
  try {
    listener =
        vtr::uring::tcp_listener::listen(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  } catch (const vtr::failure& f) {
    std::printf("cannot listen: %s\n", f.what());
    return 1;
  }
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> buffers{2048};
  std::array<std::string, 3> heard;
  vtr::exec::run(loop, afternoon(loop, ring, listener, buffers, heard), ring);
  vtr::exec::drain(loop, ring); // the visits that are still being ended
  std::printf("Ada heard: %sGrace heard: %sEdsger heard: %s", heard[0].c_str(), heard[1].c_str(),
              heard[2].c_str());
}
