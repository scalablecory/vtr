// The door of a club, whose members sign up with a name and a password. The program keeps a line
// for each member, from which nobody reads the password, and its lamp goes on blinking while
// it checks one.
#include <map>
#include <print>
#include <string>
#include <vtr/exec/with_scope.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/passwords/keeper.hpp>

using namespace vtr;

// guide: club
struct club {
  passwords::keeper& passwords;
  std::map<std::string, std::string> members; // a name, and the line that is kept for it

  task<void> join(std::string name, std::string typed) {
    members[name] = co_await passwords.keep(typed);
  }

  task<bool> opens_for(std::string name, std::string typed) {
    const auto found = members.find(name);
    const std::string kept = found == members.end() ? "" : found->second; // empty: nobody
    const auto answer = co_await passwords.check({.typed = typed, .kept = kept});
    if (answer.outdated()) {
      const auto anew = co_await passwords.keep(typed);
      if (members[name] == kept) // the member may have taken another password meanwhile
        members[name] = anew;
    }
    co_return bool(answer);
  }
};
// guide: end

task<void> knock(club& club, std::string name, std::string typed) {
  const bool opens = co_await club.opens_for(name, typed);
  std::println("{}: {}", name, opens ? "come in" : "wrong name or password");
}

task<void> blink(exec::executor& loop, int& blinks, io::cancel_token stop) {
  while (co_await loop.sleep_for(time::milliseconds(10), stop))
    ++blinks;
}

task<void> evening(net::system_network& net) {
  // What a line costs to make, and to whoever steals it and tries words: 19 MiB and 0.03 s.
  passwords::keeper passwords(net.loop(), crypto::argon2_cost::small_machine(), net.entropy());
  club club{passwords, {}};
  co_await club.join("ada", "seven green bottles");
  co_await club.join("ben", "my dog is called Max");
  std::println("ada is kept as {}...", club.members["ada"].substr(0, 31));

  int blinks = 0;
  co_await exec::with_scope([&](exec::open_scope& lamp) -> task<void> {
    lamp.start(blink(net.loop(), blinks, lamp.token()));
    co_await exec::with_scope([&](exec::open_scope& door) {
      door.start(knock(club, "ada", "seven green bottles"));
      door.start(knock(club, "ben", "seven green bottles"));
      door.start(knock(club, "eve", "let me in"));
      door.start(knock(club, "ben", "my dog is called Max"));
      std::println("{} at the door", passwords.waiting());
    });
    lamp.cancel();
  });
  std::println("The lamp {}.", blinks >= 5 ? "went on blinking" : "stood still");
}

int main() {
  try {
    net::run([](auto& net) { return evening(net); });
  } catch (const failure& e) {
    std::println("{}", e.what());
    return 1;
  }
}
