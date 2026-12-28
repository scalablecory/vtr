# passwords: the passwords of your users, kept so that a thief learns nothing

Your program has users, and each has a password. If you keep it as it was typed, whoever
gets your file has it, and most people use the same one elsewhere. So a program keeps
something from which the password can be checked and not read. To make that slow for a
thief, it is slow for you too, and a server that stops for each login stops for everybody.
`passwords` does the slow part in small steps between your other work.

## A first program

A club opens its door to members. They sign up with a name and a password. While the
program checks one, others knock, and the lamp above the door goes on blinking.

<!-- example: examples/club_door.cpp -->
```cpp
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
```

<!-- output: examples/club_door.out -->
```text
ada is kept as $argon2id$v=19$m=19456,t=2,p=1$...
4 at the door
ada: come in
ben: wrong name or password
eve: wrong name or password
ben: come in
The lamp went on blinking.
```

Link `vtr::passwords`, and what gives you a loop: here `vtr::net-system`. What the two
calls do for you:

- **The line says all that a check needs.** It holds the cost, a salt that is different
  for each member, and the result. Keep it as text where you keep the member's name. It
  has up to 118 characters: a column that is shorter cuts it, and nobody gets in.
- **A name that nobody has takes as long as a wrong password.** Give an empty `kept` for
  it, as `opens_for` does. If you answer at once instead, a stranger learns from the time
  who your members are.
- **You cannot compare by accident.** Give `check` a password that was kept as it was
  typed, and it throws. The two texts have names, so they cannot change places.
- **The lamp waits half a millisecond** for a step of the work, or now and then for two
  such steps. The four at the door are served in the order in which they came.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Things to do with it

### Choose the cost

`crypto::argon2_cost::small_machine()` takes 19 MiB and about 0.03 s on a desktop of 2020.
That is the bound of your server: one core checks some 30 passwords a second, and nothing
else. If 60 people log in at one moment, the last one waits two seconds.

A higher cost makes each guess dearer for a thief, and each login longer for you. When you
raise it, the old lines go on working. `outdated()` is true for a right password whose
line was kept at a lower cost, and at that moment you have the password to keep it anew,
as `opens_for` does. Until all have come by, a wrong password for an old line takes as
long as for a new one.

### Refuse when too many wait

Anybody can send logins, and each costs you 0.03 s. `passwords.waiting()` says how many
there are. Look at it before you call `check`, and refuse from the number on that you
choose, as a web server does with a 503:

<!-- example: examples/club_rush.cpp#rush -->
```cpp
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
```

Of twenty at the door at one moment, eight are looked at:

<!-- output: examples/club_rush.out -->
```text
12 times: come again in a moment
6 times: come in
2 times: wrong name or password
```

Count the failures for each name as well: `passwords` lets somebody guess as often as they
like.

### Stop when the visitor has gone

`check` and `keep` take a `cancel_token` at the end, from `io::within` as above or from
your server. A login that is stopped leaves the line at once, or ends at its next step.
The answer is then false, and `stopped()` is true: nobody is let in by a check that was
not made. `keep` gives an empty `std::optional`.

### In a program without a loop

A program that has nothing else to do calls `crypto::keep_password` and
`crypto::check_password` from [`crypto`](../crypto/USAGE.md). The lines are the same.

### Without an operating system

It runs in an image as it is. The memory is one piece of the page heap, whose pieces are
powers of two: 32 MiB for `small_machine()`. A machine that has not so much says so with
`std::bad_alloc` when the keeper is made, not at the first login. Give it memory of your
own then, `cost.blocks()` pieces of 1 KiB, as the last argument.

## When it goes wrong

| What you see | Why | What to do |
|---|---|---|
| "what is kept for this user is no line that begins with $argon2id$v=19$ and is whole" | the password itself was kept, another program's form, or a line that was cut | look at what lies there; make the column 118 characters or more; let the user set a new password |
| "the line that is kept for this user asks for more than 1 GiB of memory or many seconds of work" | the line is damaged, or somebody else wrote it | let the user set a new password |
| "the passphrase is empty, and would keep nobody out", from `keep` | nothing was typed | ask again |
| "the program asks for so little memory or work" | the cost is too low, or was meant in MiB | take a named one |
| `std::bad_alloc` when the program starts | the memory for one run is not there | a lower cost, or memory of your own |
| a panic: "a passwords::keeper was destroyed before its tasks" | the keeper lived in a function that ended first | keep it beside your server |

## Testing your program

Take a `crypto::weak_cost` in your tests, or each login takes its 0.03 s:
`passwords::keeper passwords(loop, crypto::weak_cost{{64, 1}}, chance);`. It is a name
that you will not type by accident. Try a name that nobody has, a password with one letter
more, and a member who changes the password while a login is under way.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The lines are those of Argon2's own reference program, and the slices were measured beside
ten waiting logins: 0.5 ms for whoever else is ready, 0.7 ms at worst, on a busy desktop.
What it does not do:

- It uses one core. Checks that run on others would let more people in at once.
- It does not know who guesses, and has no sessions. Both are your server's.
- It has not run on physical hardware without an operating system.

What a program would want besides:

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "checks do not run in other threads" breaks 4: a server with eight cores waits
  as long as one with a single core. Wanted: checks on the other cores, behind the same
  two calls.
