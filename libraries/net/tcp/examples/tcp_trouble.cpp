// How each kind of trouble looks from the program that opened the connection, and when.
#include "tcp_line.hpp"
#include <cstdio>
#include <functional>
#include <vtr/io/error.hpp>

using vtr::time::seconds;

// Runs until the client's connection is over or `limit` has passed, and says how it stands.
void show(const char* what, line& wire, vtr::time::duration limit = seconds(24 * 3600)) {
  const instant end = wire.now + limit;
  while (!wire.client.tcp.finished() && wire.now < end && wire.step()) {
  }
  if (!wire.client.tcp.finished()) {
    std::printf("%-26s still open after a day\n", what);
    return;
  }
  const auto why = wire.client.tcp.error();
  const std::string_view text = why ? vtr::io::to_string(*why) : "closed";
  std::printf("%-26s %.*s after %lld s\n", what, static_cast<int>(text.size()), text.data(),
              static_cast<long long>((wire.now - (end - limit)).count_ms() / 1000));
}

// Goes on until both sides know that they are connected.
void connect(line& wire) {
  while (wire.server.tcp.current() != tcp::state::established && wire.step()) {
  }
}

int main() {
  const std::vector<std::byte> data(100'000);
  {
    line wire({});
    wire.refuses = true;
    show("nobody listens", wire);
  }
  {
    line wire({});
    wire.cut = true;
    show("no answer at all", wire);
  }
  {
    line wire({});
    connect(wire);
    wire.server.tcp.abort();
    show("the other end gives up", wire);
  }
  {
    line wire({});
    connect(wire);
    wire.cut = true;
    wire.client.tcp.write(data);
    show("cut, with data under way", wire);
  }
  {
    line wire({});
    connect(wire);
    wire.cut = true;
    show("cut, with nothing to say", wire);
  }
  {
    line::settings s;
    s.options.keepalive = true;
    s.options.keepalive_idle = seconds(60);
    s.options.keepalive_interval = seconds(10);
    line wire(s);
    connect(wire);
    wire.cut = true;
    show("the same, with keepalive", wire);
  }
  {
    line::settings s;
    s.buffer = 8 * 1024;
    line wire(s);
    connect(wire);
    std::span<const std::byte> rest = data; // and the server never reads
    do {
      rest = rest.subspan(wire.client.tcp.write(rest));
    } while (wire.server.tcp.readable_bytes() < s.buffer && wire.step());
    show("the other end never reads", wire);
  }
}
