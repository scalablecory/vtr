// Tests a program that asks a thermometer in the lab, every minute: with one that is slow, one
// that stops in the middle, a cable that is pulled out, and for an hour.
#include <array>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <vtr/core/failure.hpp>
#include <vtr/io/within.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/net/testing/server.hpp>
#include <vtr/time/time.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::testing::step;

// guide: app
// The line that the thermometer says, such as "21.5\n". None when it stops before its end.
task<std::optional<std::string>> read_line(auto& net, io::cancel_token stop) {
  auto names = net.resolver();
  auto lab = co_await net::connect(net, names, "lab.example", 7000, stop);
  if (!lab)
    co_return std::nullopt; // asked to stop
  std::string line;
  while (!line.ends_with('\n')) {
    std::array<char, 16> some;
    const auto got =
        co_await lab->read(lease::borrow(std::as_writable_bytes(std::span(some))), stop);
    if (!got.status || *got.status == 0)
      co_return std::nullopt;
    line.append(some.data(), *got.status);
  }
  co_return line;
}

// The same in words, for whoever looks at the screen.
task<std::string> temperature(auto& net) {
  try {
    const auto line = co_await io::within(
        net.loop(), 5_s, [&](io::cancel_token stop) { return read_line(net, stop); });
    co_return line.value_or("unknown\n");
  } catch (const connection_failure& e) { // no such name, or nobody answers
    co_return std::string(e.what()) + "\n";
  }
}

// Asks every minute, and says when the answer is another one than before.
task<void> watch(auto& net, io::cancel_token stop) {
  const auto start = net.loop().now();
  std::string last;
  while (!stop.requested()) {
    const auto now = co_await temperature(net);
    const auto minute = int((net.loop().now() - start).count_ms() / 60'000);
    if (now != last)
      std::printf("minute %2d: %s", minute, now.c_str());
    last = now;
    (void)co_await net.loop().sleep_for(1_min, stop);
  }
}
task<void> watch_for(auto& net, time::duration how_long) {
  (void)co_await io::within(net.loop(), how_long,
                            [&](io::cancel_token stop) { return watch(net, stop); });
}
// guide: end

int main() {
  // guide: steps
  const auto asks = [](auto& on) { return temperature(on); };
  net::testing::made_up_network net;
  net::testing::server lab(net, "lab.example", 7000, {step::says("21.5\n")});
  std::printf("good:   %s", net::run(net, asks).c_str());
  lab.plays({step::drips("21.5\n", 500_ms)}); // a byte at a time
  std::printf("slow:   %s", net::run(net, asks).c_str());
  lab.plays({step::says("21."), step::hangs_up()});
  std::printf("half:   %s", net::run(net, asks).c_str());
  lab.plays({step::says("21."), step::unplugs(), step::says("5\n")});
  std::printf("pulled: %s", net::run(net, asks).c_str());
  // guide: end

  // guide: hour
  net.plug_in();
  lab.plays({step::says("21.5\n")});
  net.after(20_min, [&] { net.unplug(); });
  net.after(30_min, [&] { net.plug_in(); });
  net::run(net, [](auto& on) { return watch_for(on, 1_h); });
  // guide: end
}
