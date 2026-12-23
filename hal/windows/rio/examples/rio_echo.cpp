// TCP echo over Registered I/O, with no executor: each connection is a detached task and the
// port itself is the event loop. The program is its own client too: it sends a line through
// the echo and prints what comes back. All of it stays on loopback.
#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/rio/stream.hpp>

namespace {
constexpr vtr::iocp::tcp_options registered{.registered_io = true};

// A read's lease is one of the engine's buffers, so the answer is sent from where the
// question arrived. The connection ends at end of stream, when no buffer is free, or when
// the peer resets it (the stream throws connection_failure: decision 0096).
vtr::task<void> echo(vtr::rio::tcp_stream stream) {
  try {
    for (;;) {
      const auto got = co_await stream.read();
      if (!got || got->empty())
        break;
      const auto sent = co_await stream.write(got->bytes());
      if (!sent)
        break;
    }
  } catch (const vtr::connection_failure&) {
  }
}

// Ends when the listener is closed. A connection beyond the engine's limits is refused by
// closing it.
vtr::task<void> serve(vtr::rio::engine& on, vtr::iocp::tcp_listener& listener) {
  for (;;) {
    auto accepted = co_await listener.accept();
    if (!accepted) {
      if (accepted.error() == vtr::io::error::closed)
        co_return;
      continue;
    }
    auto stream = vtr::rio::tcp_stream::adopt(on, std::move(*accepted));
    if (stream)
      vtr::start_detached(echo(std::move(*stream)));
  }
}

vtr::task<void> ask(vtr::rio::engine& on, vtr::io::ipv4_endpoint server, bool* echoed, bool* done) {
  static constexpr std::string_view line = "hello, registered buffers\n";
  auto connected = co_await vtr::iocp::connect(on.owner(), server, {}, registered);
  if (connected) {
    auto stream = vtr::rio::tcp_stream::adopt(on, std::move(*connected));
    if (stream) {
      (void)co_await stream->write(std::as_bytes(std::span(line)));
      const auto got = co_await stream->read();
      if (got) {
        const auto bytes = got->bytes();
        std::printf("%.*s", static_cast<int>(bytes.size()),
                    reinterpret_cast<const char*>(bytes.data()));
        *echoed =
            bytes.size() == line.size() && std::memcmp(bytes.data(), line.data(), line.size()) == 0;
      }
    }
  }
  *done = true;
}
} // namespace

int main() {
  vtr::iocp::port port;
  vtr::rio::engine on(
      port,
      {.requests = 48, .buffers = 32, .buffer_size = 4096, .close_wait = vtr::time::seconds(5)});
  auto listener = vtr::iocp::tcp_listener::listen(
      port, {vtr::io::ipv4_address::from_octets(127, 0, 0, 1), 0}, 16, registered);
  vtr::start_detached(serve(on, listener));
  bool echoed = false, done = false;
  vtr::start_detached(ask(on, listener.local_endpoint(), &echoed, &done));
  while (!done)
    port.wait(vtr::time::instant::max());
  listener.close();
  // The echo sees its client's end, and both connections close without a reset.
  while (port.in_flight() != 0 || on.reserved() != 0)
    port.wait(vtr::time::instant::max());
  return echoed && on.stats().closed_clean == 2 ? 0 : 1;
}
