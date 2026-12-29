// A ticket machine at a busy counter, on every core: whoever connects draws a number, and nobody
// has the same. When the roll of 100 is empty, it goes home. Try it with `nc localhost 7001`.
#include <algorithm>
#include <array>
#include <cstdio>
#include <span>
#include <string>
#include <vtr/core/failure.hpp>
#include <vtr/net/system_cores.hpp>
#include <vtr/sync/guarded.hpp>

using namespace vtr;

struct roll {
  int drawn = 0;
  int left = 100;
};

// The next number, or 0 when there is none. What belongs together is done in one with(): another
// core may have drawn the last one just before.
int draw(sync::guarded<roll>& tickets) {
  return tickets.with([](roll& it) {
    if (it.left == 0)
      return 0;
    --it.left;
    return ++it.drawn;
  });
}

// Runs once on each core, with a network of its own. All of them have the one roll.
task<void> hand_out(auto& net, sync::guarded<roll>& tickets) {
  auto door = net.listen({io::ipv6_address::any(), 7001}); // one door, whose visitors they share
  const io::cancel_token over = net.core().stop();
  while (!over.requested()) {
    auto visitor = co_await door.accept(over);
    if (!visitor)
      continue; // it has hung up already, or the machine goes home
    const int number = draw(tickets);
    const std::string words =
        number != 0 ? "number " + std::to_string(number) + "\n" : "the roll is empty\n";
    std::array<std::byte, 32> room;
    auto text = lease::borrow(room);
    std::ranges::copy(std::as_bytes(std::span(words)), text.append(words.size()).begin());
    (void)co_await visitor->write(std::move(text));
    if (number == 100)
      net.core().end_all(); // the other cores too
  }
}

int main() try {
  sync::guarded<roll> paper;
  net::run_on_every_core([](auto& net, auto& tickets) { return hand_out(net, tickets); }, paper);
  std::printf("%d numbers drawn\n", paper.with([](const roll& it) { return it.drawn; }));
} catch (const failure& e) { // the port is taken, or this system gives no sockets
  return std::puts(e.what()), 1;
}
