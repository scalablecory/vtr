# passwords: the passwords of your users, kept so that a thief has to guess each one

Your program has users, and each has a password. If you keep it as it was typed, whoever
gets your file has it, and most people use the same one elsewhere. So a program keeps
something from which the password can be checked and not read. A thief can then only
guess, and each guess is made slow. It is as slow for you, and a server that stops for
each login stops for everybody. `passwords` does the slow part in small steps between your
other work.

## A first program

A club opens its door to members. They sign up with a name and a password. While the
program checks one, others knock, and the lamp above the door goes on blinking.

<!-- example: examples/club_door.cpp -->
```cpp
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
```

<!-- output: examples/club_door.out -->
```text
cat: the passphrase is empty, and would keep nobody out
ada: welcome
ben: welcome
ada: somebody has that name
ada is kept as $argon2id$v=19$m=19456,t=2,p=1$...
dan: wrong name or password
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

What the program itself has to do:

- **A yes is about the line that you gave.** While ada waits at the door she may leave the
  club, or change a password that somebody else knows, and another ada may sign up.
  `opens_for` says yes only if the name still has that line, and else looks once more.
  With a database, let it change the line only where it is still the old one.
- **A name that is taken stays with its owner.** `join` looks after the wait, as two
  people may ask for one name at the same time. If it wrote the line in any case, a
  stranger could sign up as ada and be ada.
- **One damaged line is one member's trouble.** `check` throws for it, and `knock` catches
  that, so the others at the door are served. The visitor hears no more than usual. Such a
  line is refused at once, so whoever takes the time can tell it from a wrong password:
  mend it soon.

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

No cost saves a password like `123456`, which is the first that a thief tries. Ask for
twelve characters or more, and take long ones.

When you change the cost, lower neither the memory nor the work, which is the memory times
the passes. A line that was kept with more of either takes longer than a name that nobody
has, and so tells that the name is there: from 64 MiB three times through to once, 178 ms
where the others take 62. Such lines do not move by themselves either. `outdated()` is
false for a line that has as much of both as today's cost, or more: it stays until its
user takes a new password.

A line with more memory than today's also takes new memory at each check and gives it back
in one go: with 256 MiB everybody else waits 0.02 s for that. If you have such lines, give
the keeper memory for the largest of them as its last argument:
`std::vector<crypto::argon2_block> memory(old_cost.blocks());`, which lives longer than
the keeper. Then nobody waits, and what the memory alone adds is small.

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

To end a login when its connection closes, ask the token to stop from the task that sees
it close. A check does not compile in `exec::when_any` or `exec::first_answer`: a race is
won by whoever has an answer, and "wrong password" is one. Let your own function return
the `login_answer`, as `opens_for` does, and the same is true of it. A `task<bool>` would
compile there, and its "no" could win. For the same reason an answer does not go into a
`std::optional` by `=`: `if (answer)` would be true for every answer.

### Leave no copy of what was typed

The library keeps no password, and wipes what it made of it. The text that your program
got is yours to wipe, once `check` or `keep` has returned its task:
`crypto::wipe(std::as_writable_bytes(std::span(typed)))`. A `std::string` that grew or was
copied has left more behind. `secrets::bytes` of [`secrets`](../secrets/USAGE.md) is a
text that erases itself.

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
| a right password is always wrong | the line was cut by exactly 11 or 21 characters, and then it may look whole | compare its length with that of a new one; let the user set a new password |
| "the passphrase is empty, and would keep nobody out", from `keep` | nothing was typed | ask again |
| "the program asks for so little memory or work" | the cost is too low, or was meant in MiB | take a named one |
| "the program asks for more than 1 GiB of memory, more than 64 lanes or many seconds of work" | the cost is too high for a login, or was meant in bytes | take a named one |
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
