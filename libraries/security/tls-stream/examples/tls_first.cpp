// Talks to a server over TLS 1.3: connects over TCP, checks the server's certificate against the
// authorities in a PEM file and the name on the command line, sends a line, reads the answer to
// the server's close_notify and sends its own.
//
//   tls_first ADDRESS PORT NAME AUTHORITIES.pem
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/tls_stream/stream.hpp>
#include <vtr/uring/net.hpp>
#include <vtr/x509/pem.hpp>

namespace io = vtr::io;
namespace tls = vtr::tls;
using provider = tls::default_provider;
using authenticator = tls::x509_authenticator<provider::schemes>;

// The time a certificate is checked against.
struct wall_clock {
  std::uint64_t unix_ms() const noexcept {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::system_clock::now().time_since_epoch())
                                          .count());
  }
};

// One connection's memory: records in, records out, plaintext waiting to be sealed, and the
// handshake's messages. Each connection has its own.
struct connection_buffers {
  std::byte in[tls::max_record], out[2 * tls::max_record], plain[4096], handshake[16384];
};

// How long the server may take for all of it: the handshake, the answer, its close_notify.
constexpr vtr::time::duration time_limit = vtr::time::milliseconds(5000);

vtr::task<void> talk(vtr::uring::ring& ring, vtr::exec::executor& loop, io::ipv4_endpoint server,
                     const tls::client_config<provider, authenticator>& config,
                     connection_buffers& buffers, int& status) {
  tls::client<provider> client(config, buffers.handshake);
  try {
    auto tcp = co_await vtr::uring::connect(ring, server);
    if (!tcp) {
      std::puts("no connection: the ring is full");
      co_return;
    }
    // It cannot move: it stays here until quiesce() has returned.
    tls::stream_state tls_stream(client, std::move(*tcp),
                                 {.in = buffers.in, .out = buffers.out, .plain = buffers.plain});
    io::cancel_source give_up;
    vtr::exec::executor::deadline limit(loop, give_up, loop.now() + time_limit);
    bool connected = false;
    try {
      connected = co_await tls_stream.handshake(give_up.token());
      if (!connected)
        std::puts("no answer: the handshake took longer than 5 s");
      else {
        std::printf("connected: TLS 1.3, cipher suite 0x%04x\n", client.cipher_suite());
        // The io::byte_stream, for code written against it. While it lives the connection
        // does; destroying it closes the connection.
        auto stream = tls_stream.handle();
        char line[] = "hello from vtr\n";
        auto out = vtr::lease::borrow(std::as_writable_bytes(std::span(line, sizeof line - 1)));
        out.set_region(0, sizeof line - 1);
        (void)co_await io::write_all(stream, std::move(out), give_up.token(),
                                     io::write_option::flush);
        std::byte answer[1024];
        bool whole = false;
        for (;;) {
          const auto got = co_await stream.read(vtr::lease::borrow(answer), give_up.token());
          if (!got.status || *got.status == 0) {
            whole = got.status.has_value(); // 0 is the server's close_notify; else the limit
            break;
          }
          std::printf("the server says: %.*s", static_cast<int>(got.buffer.size()),
                      reinterpret_cast<const char*>(got.buffer.bytes().data()));
        }
        if (!whole)
          std::puts("no answer: the server took longer than 5 s, the answer may be short");
        else {
          // Our close_notify: the server's side ends as cleanly as ours.
          (void)co_await stream.write(vtr::lease::borrow(std::span(answer, 0)), give_up.token(),
                                      io::write_option::flush_and_shutdown_write);
          std::puts("the server closed the connection with close_notify, and so did we");
          status = 0;
        }
      }
    } catch (const vtr::failure& failed) {
      if (const auto alert = tls_stream.failure())
        std::printf("refused: %s, by %s\n", tls::alert_name(*alert),
                    tls_stream.peer_failed() ? "the server" : "us");
      else if (connected && failed.is(vtr::errc::connection_reset))
        std::puts("cut off: the connection ended without close_notify, the answer may be short");
      else
        std::printf("failed: %s\n", failed.what());
    }
    tls_stream.close();
    co_await tls_stream.quiesce(); // before the state and its buffers go
  } catch (const vtr::failure& failed) {
    std::printf("no connection: %s\n", failed.what());
  }
}

int main(int argc, char** argv) {
  const auto address = argc > 4 ? io::parse_ipv4(argv[1]) : std::nullopt;
  std::uint16_t port = 0;
  const char* const port_end = argc > 4 ? argv[2] + std::strlen(argv[2]) : nullptr;
  if (!address || std::from_chars(argv[2], port_end, port).ptr != port_end || port == 0) {
    std::puts("usage: tls_first ADDRESS PORT NAME AUTHORITIES.pem");
    return 2;
  }

  // Every certificate in the file is an authority this client trusts.
  std::ifstream file(argv[4]);
  const std::string text{std::istreambuf_iterator<char>(file), {}};
  const auto authorities = vtr::x509::read_pem(text);
  if (!authorities) {
    std::printf("%s: %.*s\n", argv[4], static_cast<int>(describe(authorities.error()).size()),
                describe(authorities.error()).data());
    return 1;
  }
  authenticator trust(authorities->certificates());

  vtr::random::getrandom_source entropy;
  auto random = vtr::crypto::hmac_drbg::instantiate({.entropy = vtr::random::entropy_ref(entropy)});
  wall_clock clock;
  vtr::uring::ring ring;
  if (!random || !ring.init()) {
    std::puts("no random numbers, or no io_uring");
    return 1;
  }
  const tls::client_config<provider, authenticator> config{.random = *random,
                                                           .clock = tls::clock_ref(clock),
                                                           .authenticator = trust,
                                                           .server_name = argv[3]};

  vtr::uring::monotonic_clock monotonic;
  vtr::exec::executor loop{vtr::time::clock_ref(monotonic)};
  static connection_buffers buffers; // 70 KB, outside the coroutine's frame
  int status = 1;
  vtr::exec::run(loop, talk(ring, loop, {*address, port}, config, buffers, status), ring);
  return status;
}
