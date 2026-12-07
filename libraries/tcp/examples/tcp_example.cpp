// tcp: the sans-I/O connection state machine. Two connections are joined in memory (no
// stack, no sockets): the caller moves segments between them, as net::stack does with
// frames. Handshake, a transfer each way and an orderly close.
#include <cstdio>
#include <cstring>
#include <vtr/tcp/tcp.hpp>

using namespace vtr;

namespace {
struct pair {
  std::byte mem[4][8192];
  tcp::connection c[2];
  time::instant now{1'000'000'000};
  std::byte payload[8192];
  bool opened = false;

  pair() {
    tcp::config cfg;
    cfg.quickack = true;
    c[0].reset(mem[0], mem[1], cfg);
    c[1].reset(mem[2], mem[3], cfg);
    c[0].open_active(tcp::seq{1000}, now); // the ISN comes from the keyed PRF in a stack
  }
  // Delivers everything either side wants to send, until both are quiet.
  void exchange() {
    for (bool moved = true; moved;) {
      moved = false;
      for (int from = 0; from < 2; ++from)
        while (auto o = c[from].next_output(now)) {
          c[from].copy_payload(*o, payload);
          o->seg.payload = std::span<const std::byte>(payload, o->payload_length);
          if (from == 0 && !opened) { // the SYN reaches a listener
            c[1].open_passive(o->seg, tcp::seq{5000}, now);
            opened = true;
          } else {
            c[1 - from].on_segment(o->seg, now);
          }
          moved = true;
        }
    }
  }
};
} // namespace

int main() {
  pair p;
  p.exchange();
  std::printf("established: %s\n", p.c[0].current() == tcp::state::established &&
                                           p.c[1].current() == tcp::state::established
                                       ? "yes"
                                       : "no");
  const char msg[] = "GET / HTTP/1.1\r\n\r\n";
  p.c[0].write(std::as_bytes(std::span(msg, sizeof msg - 1)));
  p.exchange();
  char got[64]{};
  const std::size_t n = p.c[1].read(std::as_writable_bytes(std::span(got)));
  std::printf("server read %zu bytes\n", n);
  p.c[0].shutdown_write();
  p.exchange();
  p.c[1].shutdown_write();
  p.exchange();
  std::printf("client %s, server %s\n", tcp::to_string(p.c[0].current()),
              tcp::to_string(p.c[1].current()));
  return n == sizeof msg - 1 && p.c[1].finished() ? 0 : 1;
}
