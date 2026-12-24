// TCP echo over Registered I/O, with no executor: each connection is a detached task and the
// port itself is the event loop. The program is its own client too: it sends a line through
// the echo and prints what comes back. All of it stays on loopback.
#include <cstdio>
#include <cstring>
#include <exception>
#include <span>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/rio/stream.hpp>

namespace {
constexpr vtr::iocp::tcp_options registered{.registered_io = true};

// guide: tcp
// Sends back what it gets. A read brings one of the engine's buffers, so the answer is sent
// from where the question arrived.
vtr::task<void> echo(vtr::rio::engine& on, vtr::iocp::tcp_stream accepted) {
  try {
    auto stream = vtr::rio::tcp_stream::adopt(on, std::move(accepted));
    if (!stream)
      co_return; // beyond the engine's limits: the connection is closed
    for (;;) {
      const auto got = co_await stream->read();
      if (!got || got->empty()) // no buffer, or the other end has said all
        co_return;
      const auto sent = co_await stream->write(got->bytes());
      if (!sent)
        co_return;
    }
  } catch (const std::exception&) { // the other end broke off, or no memory
  }
}
// guide: end

// Ends when the listener is closed, or when Windows has no socket for the next connection: a
// server that goes on uses io::accept_loop, which waits and asks again, and so an executor.
vtr::task<void> serve(vtr::rio::engine& on, vtr::iocp::tcp_listener& listener) {
  for (;;) {
    auto accepted = co_await listener.accept();
    if (!accepted)
      co_return;
    vtr::start_detached(echo(on, std::move(*accepted)));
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
      port, {.buffer_size = 4096, .close_wait = vtr::time::seconds(5), .connections = 16});
  auto listener = vtr::iocp::tcp_listener::listen(
      port, {vtr::io::ipv4_address::from_octets(127, 0, 0, 1), 0}, 16, registered);
  if (!vtr::start_detached(serve(on, listener))) // no memory for its frame
    return 1;
  bool echoed = false, done = false;
  if (!vtr::start_detached(ask(on, listener.local_endpoint(), &echoed, &done)))
    done = true;
  while (!done)
    port.wait(vtr::time::instant::max());
  listener.close();
  // The echo sees its client's end, and both connections close without a reset.
  while (port.in_flight() != 0 || on.reserved() != 0)
    port.wait(vtr::time::instant::max());
  return echoed && on.stats().closed_clean == 2 ? 0 : 1;
}
