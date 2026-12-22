// http3: one GET answered over an in-memory QUIC link, without a network. quic's testing
// harness (vtr/quic/testing/harness.hpp) holds a client and a server connection on a
// simulated link; the server side runs an http3::server_connection, the client side writes
// raw HTTP/3: its control stream with SETTINGS, then a request whose field section uses
// QPACK's static table only. A real composition drives a quic::endpoint over
// io::datagram_socket with a TLS 1.3 session, and hands each event on the same way.
#include <cstdio>
#include <string_view>
#include <vtr/http3/connection.hpp>
#include <vtr/quic/testing/harness.hpp>

namespace h3 = vtr::http3;
namespace qt = vtr::quic::testing;

namespace {

// The client's control stream: its type, then an empty SETTINGS frame (every default).
constexpr std::byte client_control[] = {std::byte{0x00}, std::byte{0x04}, std::byte{0x00}};
// GET https://example.com/ as one HEADERS frame: Required Insert Count and Base 0, then
// static references :method GET (17), :scheme https (23), :path / (1), and :authority
// (0) with the literal value "example.com".
constexpr std::byte request[] = {std::byte{0x01}, std::byte{0x12}, std::byte{0x00}, std::byte{0x00},
                                 std::byte{0xd1}, std::byte{0xd7}, std::byte{0xc1}, std::byte{0x50},
                                 std::byte{0x0b}, std::byte{'e'},  std::byte{'x'},  std::byte{'a'},
                                 std::byte{'m'},  std::byte{'p'},  std::byte{'l'},  std::byte{'e'},
                                 std::byte{'.'},  std::byte{'c'},  std::byte{'o'},  std::byte{'m'}};

} // namespace

int main() {
  qt::harness link;
  vtr::alloc::arena_memory memory;
  h3::server_connection server(link.server, memory);
  if (!link.handshake())
    return 1;
  const auto control = link.client.open_stream(vtr::quic::stream_kind::uni);
  const auto stream = link.client.open_stream(vtr::quic::stream_kind::bidi);
  if (!control || !stream)
    return 1;
  (void)link.client.write(*control, client_control, vtr::io::write_option::flush);
  (void)link.client.write(*stream, request, vtr::io::write_option::flush_and_shutdown_write);

  std::size_t answered = 0, received = 0;
  bool done = false;
  const bool finished = link.run_until([&] {
    vtr::quic::event e;
    while (link.server.poll_event(e))
      server.on_quic_event(e);
    h3::event ev;
    while (server.poll(ev)) {
      if (ev.kind != h3::event_kind::request)
        continue;
      const vtr::http::request_head* head = server.request_head(ev.stream);
      std::printf("http3: %.*s %.*s for %.*s\n", static_cast<int>(head->method.size()),
                  head->method.data(), static_cast<int>(head->target.size()), head->target.data(),
                  static_cast<int>(head->host.size()), head->host.data());
      constexpr std::string_view body = "hello over HTTP/3\n";
      const vtr::http::field fields[] = {{"content-type", "text/plain"}};
      if (server.respond(ev.stream, 200, fields,
                         {reinterpret_cast<const std::byte*>(body.data()), body.size()}))
        ++answered;
    }
    while (link.client.poll_event(e)) {
      if (e.kind != vtr::quic::event_kind::readable || e.stream != *stream)
        continue;
      std::byte buf[512];
      bool fin = false;
      while (const auto r = link.client.read(*stream, buf, fin)) {
        received += *r;
        done = done || fin; // set on the read that reaches the stream's end
        if (*r == 0)
          break;
      }
    }
    return done;
  });
  std::printf("http3: %zu response(s), %zu octets of HEADERS and DATA frames\n", answered,
              received);
  return finished && answered == 1 && received > 0 ? 0 : 1;
}
