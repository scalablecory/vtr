// How each kind of trouble looks from the program that opened the connection, and when.
#include <cstdio>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/io/error.hpp>
#include <vtr/tcp/testing/line.hpp>

namespace tcp = vtr::tcp;
using tcp::testing::line;
using vtr::time::instant;
using vtr::time::seconds;

// Runs until the client's connection is over or a day has passed, and says how it stands.
void show(const char* what, line& wire) {
  const instant start = wire.now;
  const instant end = start + seconds(24 * 3600);
  while (!wire.client.finished() && wire.now < end && wire.step()) {
  }
  if (!wire.client.finished()) {
    std::printf("%-26s still open after a day\n", what);
    return;
  }
  const auto why = wire.client.error();
  const std::string_view text = why ? vtr::io::to_string(*why) : "closed";
  std::printf("%-26s %.*s after %lld s\n", what, static_cast<int>(text.size()), text.data(),
              static_cast<long long>((wire.now - start).count_ms() / 1000));
}

// Goes on until both sides know that they are connected.
void connect(line& wire) {
  wire.run_until([&] { return wire.server.current() == tcp::state::established; });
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
    wire.trouble.cut = true;
    show("no answer at all", wire);
  }
  {
    line wire({});
    connect(wire);
    wire.server.abort();
    show("the other end gives up", wire);
  }
  {
    line wire({});
    connect(wire);
    wire.trouble.cut = true;
    wire.client.write(data);
    show("cut, with data under way", wire);
  }
  {
    line wire({});
    connect(wire);
    wire.trouble.cut = true;
    show("cut, with nothing to say", wire);
  }
  {
    line wire({.client = {.keepalive = true,
                          .keepalive_idle = seconds(60),
                          .keepalive_interval = seconds(10)}});
    connect(wire);
    wire.trouble.cut = true;
    show("the same, with keepalive", wire);
  }
  {
    constexpr std::size_t buffer = 8 * 1024;
    line wire({.buffer = buffer});
    connect(wire);
    std::span<const std::byte> rest = data; // and the server never reads
    do {
      rest = rest.subspan(wire.client.write(rest));
    } while (wire.server.readable_bytes() < buffer && wire.step());
    show("the other end never reads", wire);
  }
}
