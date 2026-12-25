// A question over UDP with a time limit: a thermometer on this machine answers each
// datagram with the temperature, and a client asks it, then asks a port where nobody
// listens, which never answers. Both sockets are io_uring's.
#include <cstdio>
#include <optional>
#include <string>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/within.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/net.hpp>

namespace io = vtr::io;
namespace uring = vtr::uring;

namespace {

// Answers one question, to the address it came from. A datagram that finds no buffer, or
// an answer lost, is no answer: the client asks again.
vtr::task<void> thermometer(uring::udp_socket& socket, vtr::buffer_pool& buffers,
                            io::cancel_token stop) {
  try {
    vtr::lease question = buffers.try_acquire();
    if (question.empty())
      co_return; // no memory: the question waits in the socket, unheard
    auto got = co_await socket.receive_from(std::move(question), stop);
    vtr::lease answer = buffers.try_acquire();
    if (!got.status || answer.empty())
      co_return;
    answer.append("21.5 C");
    (void)co_await socket.send_to(std::move(answer), got.status->source, stop);
  } catch (const vtr::failure& f) {
    std::printf("thermometer: %s\n", f.what());
  }
}

// guide: ask
// Sends the question and waits for an answer from `to` until the token says stop. Returns
// the answer's text, or nothing: the time was up, no memory was free, or the question could
// not go (no route to `to`).
vtr::task<std::optional<std::string>> ask(uring::udp_socket& socket, vtr::buffer_pool& buffers,
                                          io::ipv4_endpoint to, io::cancel_token stop) {
  vtr::lease question = buffers.try_acquire();
  if (question.empty())
    co_return std::nullopt;
  question.append("temperature?");
  auto sent = co_await socket.send_to(std::move(question), to, stop);
  if (!sent.status)
    co_return std::nullopt;
  for (;;) {
    vtr::lease answer = buffers.try_acquire();
    if (answer.empty())
      co_return std::nullopt; // an empty buffer would take the datagram into no bytes
    auto got = co_await socket.receive_from(std::move(answer), stop);
    if (!got.status)
      co_return std::nullopt; // canceled at the limit, or no slot for the receive
    if (got.status->source != to || got.status->truncated)
      continue; // somebody else's datagram, or one too long: not the answer
    const auto text = got.buffer.bytes();
    co_return std::string(reinterpret_cast<const char*>(text.data()), text.size());
  }
}
// guide: end

vtr::task<void> morning(vtr::exec::executor& loop, uring::udp_socket& client,
                        uring::udp_socket& server, io::ipv4_endpoint nobody,
                        vtr::buffer_pool& buffers, io::cancel_source& done) {
  if (!loop.spawn(thermometer(server, buffers, done.token())))
    co_return;
  try {
    // guide: limit
    const io::ipv4_endpoint thermometer_at = server.local_endpoint();
    for (const io::ipv4_endpoint to : {thermometer_at, nobody}) {
      const auto answer =
          co_await io::within(loop, vtr::time::milliseconds(100), [&](io::cancel_token stop) {
            return ask(client, buffers, to, stop);
          });
      std::printf("%s: %s\n", to == thermometer_at ? "the thermometer" : "a port nobody listens on",
                  answer ? answer->c_str() : "no answer in 100 ms");
    }
    // guide: end
  } catch (const vtr::failure& f) { // a socket that failed
    std::printf("client: %s\n", f.what());
  }
  done.request_cancel(); // the thermometer, if it is still waiting
}

} // namespace

int main() {
  uring::ring ring;
  if (const auto ready = ring.init(); !ready) { // an old kernel, or io_uring forbidden here
    std::printf("no io_uring here: %s\n", io::to_string(ready.error()).data());
    return 1;
  }
  const io::ipv4_address here = io::ipv4_address::from_octets(127, 0, 0, 1);
  uring::udp_socket client, server, closed_port;
  try {
    client = uring::udp_socket::bind(ring, {here, 0});
    server = uring::udp_socket::bind(ring, {here, 0});
    closed_port = uring::udp_socket::bind(ring, {here, 0});
  } catch (const vtr::failure& f) {
    std::printf("cannot bind: %s\n", f.what());
    return 1;
  }
  // A port that was ours and is closed now: nobody listens there.
  const io::ipv4_endpoint nobody = closed_port.local_endpoint();
  closed_port.close();
  // guide: taken
  try {
    uring::udp_socket::bind(ring, server.local_endpoint());
    std::puts("the thermometer's port, bound twice");
  } catch (const vtr::state_conflict& f) {
    std::printf("binding the thermometer's port again: %s\n", io::to_string(f.code()).data());
  }
  // guide: end
  uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> buffers{512};
  io::cancel_source done;
  vtr::exec::run(loop, morning(loop, client, server, nobody, buffers, done), ring);
  vtr::exec::drain(loop, ring); // the thermometer's end
}
