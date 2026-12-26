// Finds a bug that shows now and then: a program that takes one read for the whole line. On a
// network that delivers in pieces, a hundred seeds are a hundred ways in which the line may
// come. The first seed that shows it shows it again in a debugger.
#include <array>
#include <cstdio>
#include <span>
#include <string>
#include <vtr/net/connect.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/net/testing/server.hpp>

using namespace vtr;
using net::testing::step;

// guide: seeds
task<std::string> first_read(auto& net) { // the bug: a line may take several
  auto names = net.resolver();
  auto lab = co_await net::connect(net, names, "lab.example", 7000);
  std::array<char, 100> room;
  const auto got = co_await lab.read(lease::borrow(std::as_writable_bytes(std::span(room))));
  co_return std::string(room.data(), got.status.value_or(0));
}

int main() {
  const std::string line = "outside -3.5, inside 21.5\n";
  int wrong = 0;
  for (unsigned seed = 1; seed <= 100; ++seed) {
    net::testing::made_up_network net({.seed = seed, .in_pieces = true});
    net::testing::server lab(net, "lab.example", 7000, {step::says(line)});
    const auto seen = net::run(net, [](auto& on) { return first_read(on); });
    if (seen != line && wrong++ == 0)
      std::printf("seed %u: \"%s\"\n", seed, seen.c_str());
  }
  std::printf("wrong with %d of 100 seeds\n", wrong);
}
// guide: end
