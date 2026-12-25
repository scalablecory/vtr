// The two applications of the usage guide's examples, shared by `quic_first.cpp` (over
// io_uring with TLS) and `quic_thermometer_test.cpp` (over the test harness's lossy link):
// a thermometer that answers each question with the temperature, and a client that asks
// once. Each is a handler: the driver (or the test) calls it whenever its connection may
// have news, and it never waits.
#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vtr/quic/connection.hpp>

namespace thermometer_example {

namespace quic = vtr::quic;

// guide: apps
// The server's application: each stream it is asked on, read to its end, gets the
// temperature back, and the stream's end with it.
struct thermometer {
  void operator()(quic::connection& c) {
    quic::event e;
    while (c.poll_event(e)) {
      if (e.kind != quic::event_kind::readable)
        continue;
      std::array<std::byte, 256> question{};
      bool fin = false;
      while (!fin) {
        auto got = c.read(e.stream, question, fin);
        if (!got || (*got == 0 && !fin))
          break; // the rest of the question has not come yet: asked again when it does
      }
      if (fin) // a new stream's send ring takes the six bytes whole
        (void)c.write(e.stream, std::as_bytes(std::span(std::string_view("21.5 C"))),
                      vtr::io::write_option::flush_and_shutdown_write);
    }
  }
};

// The client's application: once the handshake is done, one question on a new stream; the
// answer read to its end, then the connection closed with no error (code 0).
struct asker {
  std::optional<quic::stream_id> stream;
  std::string answer;
  void operator()(quic::connection& c) {
    quic::event e;
    while (c.poll_event(e)) {
    }
    if (!c.handshake_confirmed())
      return;
    if (!stream) {
      auto opened = c.open_stream(quic::stream_kind::bidi);
      if (!opened)
        return;
      stream = *opened;
      // A new stream's send ring takes the twelve bytes whole, and the FIN with them.
      (void)c.write(*stream, std::as_bytes(std::span(std::string_view("temperature?"))),
                    vtr::io::write_option::flush_and_shutdown_write);
    }
    std::array<std::byte, 256> got{};
    bool fin = false;
    for (;;) {
      auto n = c.read(*stream, got, fin);
      if (!n || (*n == 0 && !fin))
        return;
      answer.append(reinterpret_cast<const char*>(got.data()), *n);
      if (fin) {
        c.close(0);
        return;
      }
    }
  }
};
// guide: end

} // namespace thermometer_example
