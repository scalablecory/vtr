// TCP echo over a completion port, with no executor: each connection is a detached task and
// the port itself is the event loop. The program is its own client too: it sends a line
// through the echo and prints what comes back. All of it stays on loopback.
#include <cstdio>
#include <cstring>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace {
vtr::fixed_buffer_pool<4096, 16> pool;

// A connection ends at end of stream, when the pool is empty, or when the peer resets it
// (the stream throws connection_failure: decision 0096).
vtr::task<void> echo(vtr::iocp::tcp_stream stream) {
  try {
    for (;;) {
      auto buffer = pool.try_acquire();
      if (buffer.empty())
        break;
      auto got = co_await stream.read(std::move(buffer));
      if (!got.status || *got.status == 0)
        break;
      auto sent = co_await vtr::io::write_all(stream, std::move(got.buffer));
      if (!sent.status)
        break;
    }
  } catch (const vtr::connection_failure&) {
  }
}

// Ends when the listener is closed, or when Windows has no socket for the next connection: a
// server that goes on needs a pause before it asks again, and so an executor.
vtr::task<void> serve(vtr::iocp::tcp_listener& listener) {
  for (;;) {
    auto accepted = co_await listener.accept();
    if (!accepted)
      co_return;
    vtr::start_detached(echo(std::move(*accepted)));
  }
}

vtr::task<void> ask(vtr::iocp::port& port, vtr::io::ipv4_endpoint server, bool* echoed,
                    bool* done) {
  static constexpr char line[] = "hello, port\n";
  auto stream = co_await vtr::iocp::connect(port, server);
  if (stream) {
    auto out = pool.try_acquire();
    std::memcpy(out.append(sizeof line - 1).data(), line, sizeof line - 1);
    (void)co_await vtr::io::write_all(*stream, std::move(out));
    auto got = co_await stream->read(pool.try_acquire());
    const auto bytes = got.buffer.bytes();
    std::printf("%.*s", static_cast<int>(bytes.size()),
                reinterpret_cast<const char*>(bytes.data()));
    *echoed = bytes.size() == sizeof line - 1 && std::memcmp(bytes.data(), line, bytes.size()) == 0;
  }
  *done = true;
}
} // namespace

int main() {
  vtr::iocp::port port;
  auto listener =
      vtr::iocp::tcp_listener::listen(port, {vtr::io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  if (!vtr::start_detached(serve(listener))) // no memory for its frame
    return 1;
  bool echoed = false, done = false;
  if (!vtr::start_detached(ask(port, listener.local_endpoint(), &echoed, &done)))
    done = true;
  while (!done)
    port.wait(vtr::time::instant::max());
  listener.close();
  while (port.in_flight() != 0) // the echo sees its client gone, the accept its listener
    port.wait(vtr::time::instant::max());
  return echoed ? 0 : 1;
}
