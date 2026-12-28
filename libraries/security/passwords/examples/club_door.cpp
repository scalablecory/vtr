// The door of a club, whose members sign up with a name and a password. The program keeps a line
// for each member, from which nobody reads the password, and its lamp goes on blinking while
// it checks one.
#include <exception>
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

  // False when somebody has the name, whose line stays: or anybody could sign up as ada.
  task<bool> join(std::string name, std::string typed) {
    const std::string line(co_await passwords.keep(typed));
    co_return members.try_emplace(name, line).second; // after the wait: two may want one name
  }

  // Yes only when `name` still has the line that was checked: meanwhile the member may have gone,
  // or taken another password, or somebody new has the name.
  task<passwords::login_answer> opens_for(std::string name, std::string typed) {
    while (true) {
      const std::string kept = line_of(name);
      const auto answer = co_await passwords.check({.typed = typed, .kept = kept});
      if (!answer)
        co_return answer;
      std::string line = kept;
      if (answer.outdated()) // kept at a lower cost than today's
        line = co_await passwords.keep(typed);
      if (line_of(name) == kept) {
        members[name] = line;
        co_return answer;
      } // else once more, with the line that is there now
    }
  }

  std::string line_of(const std::string& name) const { // empty: nobody has that name
    const auto found = members.find(name);
    return found == members.end() ? "" : found->second;
  }
};
// guide: end

task<void> sign_up(club& club, std::string name, std::string typed) {
  try {
    const bool free = co_await club.join(name, typed);
    std::println("{}: {}", name, free ? "welcome" : "somebody has that name");
  } catch (const failure& e) { // no password
    std::println("{}: {}", name, e.what());
  }
}

task<void> knock(club& club, std::string name, std::string typed) {
  bool opens = false;
  try {
    opens = bool(co_await club.opens_for(name, typed));
  } catch (const std::exception& e) { // the line is damaged, or there is no memory
    std::println(stderr, "for the club alone: {}: {}", name, e.what());
  }
  std::println("{}: {}", name, opens ? "come in" : "wrong name or password");
}

// The lamp above the door, while somebody waits.
task<void> blink(exec::executor& loop, const passwords::keeper& passwords, int& blinks) {
  for (; passwords.waiting() != 0; ++blinks)
    (void)co_await loop.sleep_for(time::milliseconds(10));
}

task<void> evening(net::system_network& net) {
  // What a line costs to make, and to whoever steals it and tries words: 19 MiB and 0.03 s.
  passwords::keeper passwords(net.loop(), crypto::argon2_cost::small_machine(), net.entropy());
  club club{passwords, {}};
  co_await exec::with_scope([&](exec::open_scope& desk) { // all at one time
    desk.start(sign_up(club, "ada", "seven green bottles"));
    desk.start(sign_up(club, "ben", "my dog is called Max"));
    desk.start(sign_up(club, "ada", "I am ada too"));
    desk.start(sign_up(club, "cat", ""));
  });
  std::println("ada is kept as {}...", club.members["ada"].substr(0, 31));
  club.members["dan"] = "hunter2"; // as an older program kept it

  int blinks = 0;
  co_await exec::with_scope([&](exec::open_scope& door) {
    door.start(knock(club, "ada", "seven green bottles"));
    door.start(knock(club, "ben", "seven green bottles"));
    door.start(knock(club, "dan", "hunter2"));
    door.start(knock(club, "eve", "let me in"));
    door.start(knock(club, "ben", "my dog is called Max"));
    std::println("{} at the door", passwords.waiting());
    door.start(blink(net.loop(), passwords, blinks));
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
