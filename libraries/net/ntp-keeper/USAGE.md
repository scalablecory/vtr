# ntp-keeper: the right time, from a server's name

A login code is refused, or two computers' logs do not fit together, and the first
question is whether this computer's clock is right. Somebody nearby knows: the network of
a firm, a university or a provider has a time server, and it has a name. Here one line
asks it, `co_await ntp::ask(net, name)`, and says how far off the clock is and how sure
that is. If you want to look once, by hand, `w32tm /stripchart` on Windows or `chronyd -Q`
on Linux does it without a program.

It runs on Linux, on Windows, and on a machine without an operating system.

## A first program

<!-- example: examples/clock_check.cpp -->
```cpp
// Says how wrong this computer's clock is. The user names the time server.
#include "clock_check.hpp"

#include <cstdio>
#include <vtr/core/output.hpp>
#include <vtr/net/system_network.hpp>

int main(int argc, char** argv) try {
  if (argc != 2)
    return std::puts("usage: clock_check TIME-SERVER"), 1;
  vtr::net::run([&](auto& net) { return check_clock(net, argv[1]); });
  return vtr::end_of_output(); // 1 when a full disk did not take all of it
} catch (const vtr::failure& e) {
  std::println("{}: {}", argv[1], e.what());
  return 1;
}
```

`check_clock` is in a header, so that a test can have it too:

<!-- example: examples/clock_check.hpp -->
```cpp
// How wrong this computer's clock is, by a time server.
#pragma once

#include <print>
#include <string_view>
#include <vtr/ntp/ask.hpp>
#include <vtr/time/text.hpp>
#include <vtr/timebase/text.hpp>

vtr::task<void> check_clock(auto& net, std::string_view server) {
  const auto told = co_await vtr::ntp::ask(net, server);
  if (told.clock_is_right())
    std::print("this computer's clock is right");
  else
    std::print("this computer's clock is {}", vtr::timebase::format(told.offset).c_str());
  std::println(", give or take {}", vtr::time::text(told.error).c_str());
}
```

<!-- output: examples/clock_check.out -->
```text
$ clock_check time.lab.example
this computer's clock is 1.2... s behind, give or take ...
$ clock_check private.example
private.example: it does not tell this machine the time
$ clock_check nowhere.example
nowhere.example: there is no such name
$ clock_check 192.0.2.1
192.0.2.1: this machine does not let the question out; its own firewall may forbid it
```

`give or take` is the server's own doubt about its clock and half of the time that the
question and its answer took. When the clock is off by less than that, nobody can tell it
from a right one, and `clock_is_right()` says so. Link `vtr::ntp-keeper`, and
`vtr::net-system` for the network of the system you build for.

The program has no server of its own, and yours should not either: ask the person who
installs it. Each server belongs to somebody. The operators of `pool.ntp.org` forbid their
name as a program's default, and give a name of its own to a maker who asks for one.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Give a device the time

A device at a door has no clock. It asks once, and its own stopwatch does the rest:

<!-- example: examples/door_diary.cpp#diary -->
```cpp
task<void> keep_diary(auto& net) {
  std::optional<ntp::answer> clock;
  while (!clock) {
    try {
      clock = co_await ntp::ask(net, "time.example");
    } catch (const failure& e) { // the network may still be asleep, or the server
      std::println("no time yet: {}", e.what());
    }
    if (!clock)
      (void)co_await net.loop().sleep_for(5_min);
  }
  for (const time::duration until_next : {7_min, 3_h, 45_s}) {
    (void)co_await net.loop().sleep_for(until_next); // somebody opens the door
    const ntp::reading now = clock->at(net.loop().now());
    std::println("{}  the door opens", timebase::format(now.utc()).c_str());
  }
}
```

<!-- output: examples/door_diary.out -->
```text
no time yet: nobody there says the time
2026-12-24 00:12:10  the door opens
2026-12-24 03:12:10  the door opens
2026-12-24 03:12:55  the door opens
```

`at` costs no packet. Its `error()` grows by 1.3 seconds a day, as much as a cheap crystal
may go wrong, so a device that runs for weeks asks again once a day or so. Not every few
seconds: servers refuse who does that.

A call allocates its coroutine frames and nothing else. On Linux the largest is 7 KiB,
most of it the resolver for the name.

## Ask more than once

One question can tell how long the way there and back took, and not how it was divided. If
the way back was longer, the time is wrong by half of the difference. That is never more
than half of the whole way, so it stays within `error`. Here the first answer is held up
for 200 ms, and the clock is right:

<!-- example: examples/busy_line.cpp#exchanges -->
```cpp
const auto told = co_await ntp::ask(net, "time.example", {.exchanges = questions});
```

<!-- output: examples/busy_line.out -->
```text
1 asked: 100.050 ms ahead, give or take 112.057 ms
4 asked: 50.050 us ahead, give or take 12.117 ms
```

With several exchanges the shortest way counts. There are two seconds between two
questions, so four take six seconds. Eight, the most, take 14 and need `.within = 15_s`.
One is enough when a person waits, or when `error` is small enough for what you do. Ask
for more over a line that others fill too, a mobile one for example, or when you need a
few milliseconds.

## When it goes wrong

No answer is a `vtr::failure`, thrown at the latest after the 10 s of `.within`. Its text
reads well behind the server's name, as in the first program:

| You see | What to do |
|---|---|
| there is no such name | look at the name |
| no name server answered | look at the network, then try again |
| nobody there says the time | the server is off, or a firewall on the way drops UDP to port 123 |
| this machine does not let the question out | allow UDP to port 123 in this computer's own firewall |
| it wants to be asked less often | wait for some minutes at least |
| it does not tell this machine the time | ask whoever runs it, or take another one |
| its own clock is not set | try again later, or take another one |

`ask`'s other reasons are in `vtr/ntp/ask_error.hpp`, and
`e.is(ntp::ask_error::nobody_answers)` asks for one. A program that tries again waits
between two tries, as the device above does.

What no error tells you: **a server that lies is believed**, and so is anybody on the way
who answers in its place, for nothing in NTP as it is used here proves who spoke. Do not
let this time alone decide whether a certificate is still good. And a computer that slept
was not counting: after a suspend, ask again.

`ask` never sets the computer's clock. That is for the person who runs it, and their
system's own service does it better.

## Testing your program

The first program again, on a network that the test makes up. Nothing leaves the test, and
the ten seconds that the program waits for a silent server pass at once:

<!-- example: examples/clock_check_test.cpp -->
```cpp
// The test of clock_check.hpp: a server that is right, one that lies, one that is silent, and a
// name that does not exist, on a network that the test makes up. Nothing leaves the program, and
// the ten seconds of patience pass at once.
#include "clock_check.hpp"

#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/ntp/testing/time_server.hpp>

using namespace vtr;
using namespace vtr::literals;

int main() {
  const auto check = [](const char* server) {
    return [server](auto& net) { return check_clock(net, server); };
  };
  net::testing::made_up_network net;
  const ntp::testing::time_server good(net, "time.example");
  net::run(net, check("time.example"));

  // One server is believed, so one that lies makes this computer look wrong.
  const ntp::testing::time_server liar(net, "liar.example", {.clock = timebase::ahead(24_h)});
  net::run(net, check("liar.example"));

  ntp::testing::time_server busy(net, "busy.example");
  busy.how.edit = [](ntp::packet& says) {
    says.stratum = 0;
    says.reference_id = ntp::rate_code;
  };
  net::testing::expect_failure(net, check("busy.example"), ntp::ask_error::asked_too_often);

  net.add_host("silent.example");
  net.silence("silent.example");
  net::testing::expect_failure(net, check("silent.example"), ntp::ask_error::nobody_answers);
  net::testing::expect_failure(net, check("nowhere.example"), ntp::ask_error::no_such_name);
}
```

<!-- output: examples/clock_check_test.out -->
```text
this computer's clock is right, give or take 12.057 ms
this computer's clock is 24 h behind, give or take 12.057 ms
```

`time_server` is `network-testing`'s. It can also lose questions, think for a while,
answer twice, or be a day behind.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is ready to compare a clock, and to date what a device writes down. What is missing is
the proof of who answered, and an object that keeps the time by itself, from several
servers.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "A clock that is kept right while the program runs, from several servers" breaks 4: a
  device that runs for months writes the loop itself, and believes one server. Wanted:
  `ntp::time_keeper time(net, {.servers = {"time.lab.example", "ntp.example"}});`.
- "NTS (RFC 8915): an answer that proves who gave it" breaks 4: nobody can check a
  certificate by this time. Wanted: `ntp::ask(net, name, {.proven = true})`.
