// Many at the door of a club at one moment: some are let in, and the rest hear at once that they
// should come again, where they would otherwise wait and hear nothing.
#include <map>
#include <print>
#include <string>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/within.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/passwords/keeper.hpp>

using namespace vtr;

// guide: rush
task<std::string> knock(exec::executor& loop, passwords::keeper& passwords, std::string typed,
                        std::string kept) {
  if (passwords.waiting() >= 8) // a quarter of a second's work
    co_return "come again in a moment";
  const auto answer = co_await io::within(loop, time::seconds(10), [&](io::cancel_token stop) {
    return passwords.check({.typed = typed, .kept = kept}, stop);
  });
  if (answer.stopped()) // nobody knows whether it was right
    co_return "come again in a moment";
  co_return answer ? "come in" : "wrong name or password";
}
// guide: end

task<void> visit(exec::executor& loop, passwords::keeper& passwords, std::string typed,
                 std::string kept, std::map<std::string, int>& heard) {
  const std::string said = co_await knock(loop, passwords, typed, kept);
  ++heard[said];
}

task<void> rush(net::system_network& net) {
  passwords::keeper passwords(net.loop(), crypto::argon2_cost::small_machine(), net.entropy());
  const std::string ada(co_await passwords.keep("seven green bottles"));
  std::map<std::string, int> heard;
  co_await exec::with_scope([&](exec::open_scope& door) {
    for (int number = 0; number < 20; ++number) {
      const bool right = number % 4 != 3;
      door.start(visit(net.loop(), passwords, right ? "seven green bottles" : "seven bottles", ada,
                       heard));
    }
  });
  for (const auto& [what, times] : heard)
    std::println("{} times: {}", times, what);
}

int main() {
  try {
    net::run([](auto& net) { return rush(net); });
  } catch (const failure& e) {
    std::println("{}", e.what());
    return 1;
  }
}
