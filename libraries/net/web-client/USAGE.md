# web-client: ask a web service from a coroutine

A program wants the next trains from a web service. What it has is an address, as people
write it. Between that and the answer lie a name to look up, two families of addresses to
try, a certificate to check, redirects to follow and a time limit over all of them. Here
that is one line, `co_await web.get(address)`, and other work goes on while it waits. If
your program is made of threads and links libcurl already, that does the same and much
more: HTTP/2, proxies, cookies, compressed answers.

It runs on Linux with io_uring and on Windows. There https believes whom Windows trusts,
which has [three things to know](../../security/tls-connect/USAGE.md#on-windows).

## A first program

The next trains from a station:

<!-- example: examples/trains.cpp -->
```cpp
// Shows the next trains from a station.
#include "trains.hpp"

#include <cstdio>
#include <vtr/core/output.hpp>
#include <vtr/net/system_network.hpp>

int main(int argc, char** argv) try {
  if (argc != 2)
    return std::puts("usage: trains STATION"), 1;
  net::run([&](auto& net) { return show_trains(net, argv[1]); });
  return end_of_output(); // 1 when a full disk did not take all of it
} catch (const failure& e) {
  std::println("trains.example: {}", e.what());
  return 1;
}
```

`show_trains` asks a service that speaks JSON. It stands in a header, so that a test can
have it too:

<!-- example: examples/trains.hpp -->
```cpp
// The next trains from a station and where each of them stops there, as a web service gives them:
// the program that trains.cpp runs on this system's network, and trains_test.cpp on one that it
// makes up.
#pragma once

#include <format>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/json/json.hpp>
#include <vtr/uri/text.hpp>
#include <vtr/web/client.hpp>

using namespace vtr;
using namespace vtr::literals;

struct train {
  int number = 0;
  std::string to;
  int minutes = 0;
  static constexpr auto json = json::members();
};
struct place {
  std::string platform;
  static constexpr auto json = json::members();
};

// What the service says there. Without it, prints why.
template <class What>
task<std::optional<What>> load(auto& web, std::string_view address) {
  auto answer = co_await web.get(address, {.within = 10_s});
  if (!answer.ok()) {
    std::println("{}: {}", address, answer.reason()); // 404 Not Found
    co_return std::nullopt;
  }
  const auto text = co_await answer.text();
  auto what = json::read<What>(text);
  if (what)
    co_return std::move(*what);
  std::println("{}", json::explain(text, what.error()));
  co_return std::nullopt;
}

task<void> show_trains(auto& net, std::string_view station) {
  web::client web(net);
  const auto page = uri::with_query("https://trains.example/next", {{"from", station}});
  const auto trains = co_await load<std::vector<train>>(web, page);
  if (!trains)
    co_return;
  for (const train& next : *trains) {
    const auto its_page = std::format("https://trains.example/trains/{}", next.number);
    const auto stop = co_await load<place>(web, its_page);
    std::println("{:>3} min  {:<12}{}", next.minutes, next.to, stop ? stop->platform : "?");
  }
}
```

<!-- output: examples/trains.out -->
```text
$ trains Utrecht
  4 min  Rotterdam   11b
 11 min  Groningen   7
$ trains Den Haag
1:42: value of the wrong type (/0/minutes)
  [{"number": 5, "to": "Delft", "minutes": "soon"}]
                                           ^
$ trains Atlantis
https://trains.example/next?from=Atlantis: 404 Not Found
```

A 404 is an answer, which the program looks at with `ok()`; that there is no answer is
thrown. `json::read` fills the program's own `struct`, by the names of its members. Link
`vtr::web-client`, `vtr::net-system` for the network of the system you build for, and
`vtr::json`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Load a file, however long it is

`text()` holds the whole body, 1 MiB at most unless you name another limit. For a film,
take the pieces as they come. Each is good until the next `read()`:

<!-- example: examples/fetch.cpp -->
```cpp
// Gets what is at a web address and writes it out, however long it is.
#include <cstdio>
#include <print>
#include <vtr/core/output.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/web/client.hpp>

using namespace vtr;

task<int> fetch(auto& net, std::string_view address) {
  web::client web(net);
  try {
    auto page = co_await web.get(address);
    if (!page.ok())
      std::println(stderr, "{}", page.reason());
    while (const auto piece = co_await page.read())
      std::fwrite(piece->data(), 1, piece->size(), stdout);
    co_return page.ok() ? 0 : 1;
  } catch (const failure& e) { // a redirect may have led to another host
    std::println(stderr, "{}: {}", web.host().empty() ? address : web.host(), e.what());
    co_return 1;
  }
}

int main(int argc, char** argv) try {
  if (argc != 2)
    return std::puts("usage: fetch ADDRESS"), 1;
  return end_of_output(net::run([&](auto& net) { return fetch(net, argv[1]); }));
} catch (const failure& e) { // no sockets here
  std::println(stderr, "{}", e.what());
  return 1;
}
```

<!-- output: examples/fetch.out -->
```text
$ fetch http://lab.example/
21.5 degrees
$ fetch http://lab.example/old
21.5 degrees
$ fetch http://lab.example/secure
nobody else has read this
$ fetch http://lab.example/nothing
404 Not Found
there is no such page
$ fetch https://www.lab.example/back
www.lab.example: it redirects from https to http, which is not followed
$ fetch https://www.lab.example/away
false.example: its certificate is from nobody that is trusted here
$ fetch http://nowhere.example/
nowhere.example: there is no such name
$ fetch lab.example
lab.example: that is not a web address: it begins with http:// or https:// and a host, and has no spaces
```

Every line is something that a server did, and no two of them read alike. Up to ten
redirects are followed, but never from https to http, where others could read along. To
another host, port or scheme only harmless fields go along, such as `Accept`: no password,
no cookie, and no field that the client does not know.

## Send a file, however large it is

`web::file` reads the file while it is sent, 16 KiB at a time, so a film takes no more
memory than a photo:

<!-- example: examples/upload.cpp#upload -->
```cpp
task<bool> upload(auto& net, std::string_view address, const char* name) {
  web::client web(net);
  auto answer = co_await web.post(address, web::file(name),
                                  {.extra = {{"Content-Type", "application/octet-stream"}}});
  std::print("{}\n{}", answer.reason(), co_await answer.text());
  co_return answer.ok();
}
```

<!-- output: examples/upload.out -->
```text
$ upload https://photos.example/garden garden.jpg
201 Created
thank you
$ upload https://photos.example/stamps garden.jpg
403 Forbidden
only stamps, please
$ upload https://photos.example/garden gardn.jpg
gardn.jpg: there is no file with this name
```

What comes from somewhere else, a camera or a database, comes from a class of your own
with one function, `std::size_t read(std::span<std::byte> room)`, or a `task` that waits
for the next bytes. It says how many it wrote, and 0 at the end. With a `size()` too the
server hears first how much it will be; without one the body goes out in chunks, which a
few servers refuse. `vtr/web/body.hpp` has the few rules.

A server that wants no such thing often says so in the middle of it. Then the rest is not
sent, and what it said is the answer, a 413 for example. The program's other tasks wait
while the disk gives a piece, which on a disk that sleeps can take seconds.

## Send something to a server of your own

A service in your own network often has a certificate that your own authority signed. Name
that authority, and only it is trusted:

<!-- example: examples/report.cpp#send -->
```cpp
task<bool> report(auto& net, const x509::certificate_list& ours, std::string_view address,
                  std::string_view degrees) {
  web::client web(net, {.authorities = ours}); // ours, and nobody else's
  const auto answer = co_await web.post(address, degrees,
                                        {.within = 5_s, .extra = {{"Content-Type", "text/plain"}}});
  std::println("{}", answer.reason());
  co_return answer.ok();
}
```

<!-- output: examples/report.out -->
```text
$ report ours.pem https://our.example/fridges/3 4.5
200 OK
$ report ours.pem https://our.example/fridges/7 4.5
404 Not Found
$ report ours.pem https://www.example/fridges/3 4.5
https://www.example/fridges/3: its certificate is from nobody that is trusted here
$ report ours.key https://our.example/fridges/3 4.5
ours.key:1: this is a private key, and a certificate was wanted: keep the key to yourself
```

`ours` comes from `x509::read_pem`, which takes the text of the file. There is no option
that turns the check off. For a device that made its own certificate, without an
authority, `.exactly` takes that one certificate in place of the authorities, or its
SHA-256 fingerprint as the device shows it, `AB:CD:...` with all 32 pairs. It holds for
every address that the client is asked for, and one with `http://` is refused, since a
server shows no certificate there.

A resolver of your own is one argument more, `web::client web(net, names, {...})`: any of
[`dns`](../dns/USAGE.md). `request("DELETE", address, "")` sends other methods. The fields
of `.extra` are written in the call, as above; options that you keep in a variable look
into an array of fields that you keep too.

A request and its body leave in one write as long as both fit into 16 KiB, so a small
report is one packet. A longer body follows its head.

A POST is never sent twice by the client. `web::error::maybe_done`, and `timed_out` too,
say that nobody here knows whether the server has done what it asked for: give each report
a number of its own, or look there before you send it again. After `nobody_answers` and
the other failures of a connection it did not go out. A server can send it on to another
one with a redirect (307 or 308): the body goes there too, a password in a field does not.

**The time limit.** `.within` covers everything until the head of the answer is there: the
lookup, the connection, the handshake and all redirects, and on a `net::machine` that has
just started its wait for an address too, which can take 40 seconds in a bad network. So
with `.within = 10_s` you have an answer or an error ten seconds after the call, whatever
was slow. It is 30 seconds unless you say otherwise. `text()` has the same time again. A
`read()` waits at most 30 seconds for the next piece, or as long as you say with
`.silence`; a whole film has no limit. The same holds for one that you send: the server
has `.silence` to take each piece, and `.within` begins anew when it has all.

With an `io::cancel_token` after the options, `web.get(address, {}, stop)`, a call can be
stopped at any of these steps, and gives a `std::optional` that is then empty.

## Know what it costs

Two requests of one client to each of two servers, for the same short page: what is
allocated until the page is read, and how long that takes when each packet travels 10 ms:

<!-- example: examples/web_client_cost.cpp#asked -->
```cpp
co_await memory_of(web, "http, a new connection:", "http://lab.example/");
co_await memory_of(web, "http, the next request:", "http://lab.example/");
co_await memory_of(web, "https, a new connection:", "https://www.lab.example/");
co_await memory_of(web, "https, the next request:", "https://www.lab.example/");
```

<!-- output: examples/web_client_cost.clang.out -->
```text
$ web_client_cost
the client: 272 bytes, an answer: 8
a secure connection: 59184 bytes
http, a new connection:   13 bytes, 28 blocks of the pool, 0 larger ones, 5 with new
http, the next request:   13 bytes, 16 blocks of the pool, 0 larger ones, 0 with new
https, a new connection:  13 bytes, 40 blocks of the pool, 0 larger ones, 21 with new
https, the next request:  13 bytes, 22 blocks of the pool, 0 larger ones, 0 with new
to a server that is 10 ms away:
http, a new connection:   60 ms
http, the next request:   20 ms
https, a new connection:  80 ms
https, the next request:  20 ms
```

That is Clang, and an answer that arrives in one piece; each further piece may take a few
blocks more. GCC joins fewer coroutines into one frame and takes about twice as many.
Among the blocks are one buffer of 16 KiB while an answer comes and two while a request
goes out. A secure connection is 64 KiB of pages beside them. The calls of `new` are the
system's files: its name servers, and for https its list of authorities, which are read
anew for each connection.

So keep one `web::client` for as long as your program asks. It keeps each connection until
90 seconds after its last request, or for as long as the server says when that is less,
and ten minutes in all. That is a socket for each, and the 64 KiB for a secure one.
`.keep_for` is another time, and 0 keeps none. A program whose work is done ends at once
all the same.

These end their connection, and the next request makes one: a body that you did not read
to its end, unless it is short; a server that says so, or that did not take all of what
you sent. A POST goes only over a connection whose last request is less than a
second old, or that the server has said it keeps for longer: a server may hang up while
the report is on its way, and nobody would know whether it came. So a program that posts
every ten seconds makes a connection each time, 80 ms above in place of 20.

## When it goes wrong

Everything that this library throws is a `web::error` with a text for people, as you saw
above. `web.host()` says whom the client was at then, which after a redirect is not whom
you asked. To act on one, ask for it:

- `e.is(web::error::timed_out)`: it took longer than `.within`. Try later.
- `web::error::no_such_name`, `nobody_answers`: the name is wrong, or the server is down.
- `web::error::local_name`: a name such as `grinder.local` belongs to a device on your own
  network, and [mdns](../mdns/USAGE.md) finds it.
- `web::error::no_cable`, `no_address`, `no_name_server`: the trouble is on this side. A
  device without an operating system tells you these; Linux and Windows do not say.
  `not_running`: the program that `net::run` was given there has ended already.
- `web::error::cut_off`: the connection broke. What came of a body until then is only a
  part.
- `web::error::maybe_done`: a POST went out, and no answer came. Look on the server
  whether it was done before you send it again.
- `web::error::too_long`: `text()` would have been longer than its limit.
- `web::error::body_too_short`: the file got shorter while it was sent. A file that is not
  there or cannot be read is a `web::file_error`.
- a `vtr::authentication_failure`: do not try again; somebody has to look.
- a `vtr::invalid_argument`: the address, the method or a field is not one that can be
  sent. A line end in a field's value is refused, so a value from a stranger adds no
  fields.

**An address from a stranger** needs a look before you ask for it. The client goes where
the address and its redirects say, and that may be your router or a service on this
machine.

## Testing your program

The first program again, on a network that the test makes up, with a server that has a name,
a certificate and bad days. Nothing leaves the test, and its time is a number: the ten
seconds that the program waits pass at once.

<!-- example: examples/trains_test.cpp -->
```cpp
// The test of trains.hpp: its server on a good day and on bad ones, on a network that the test
// makes up. Nothing leaves the program, and the ten seconds pass at once.
#include "trains.hpp"

#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/web/testing/server.hpp>

int main() {
  const auto ask = [](auto& net) { return show_trains(net, "Utrecht"); };
  net::testing::made_up_network net;
  web::testing::server trains(net, "https://trains.example");
  trains.answer("/next?from=Utrecht", R"([{"number": 2865, "to": "Leiden", "minutes": 4}])");
  trains.answer("/trains/2865", R"({"platform": "11b"})");
  net::run(net, ask);

  trains.certificate_expired();
  net::testing::expect_failure(net, ask, web::error::certificate_expired);

  trains.works_again();
  trains.hang_after(10); // bytes of its answer
  net::testing::expect_failure(net, ask, web::error::timed_out);
}
```

<!-- output: examples/trains_test.out -->
```text
  4 min  Leiden      11b
```

Nothing in the program knows of the test. The certificate is checked as everywhere, against
an authority that only this network trusts, and on the network's own date. When a failure is
another one than expected, the test ends with both and the network's time, as `expected the
failure "it took too long", and it was "its certificate is for another name", after 0.06 s`.

A server answers by path, with a status and fields if you like, and can `refuse_connections`,
`hang_up_after` some bytes or `drip` them. What no such word is for, it does step by step:

<!-- example: examples/web_client_app_test.cpp#app -->
```cpp
// The program's own function.
task<std::string> door_state(auto& net) {
  web::client web(net);
  try {
    auto answer = co_await web.get("https://door.example/state", {.within = 5_s});
    if (!answer.ok())
      co_return "unknown";
    co_return std::string(co_await answer.text(16));
  } catch (const failure& e) {
    co_return std::string("unknown: ") + e.what();
  }
}
```

<!-- example: examples/web_client_app_test.cpp#cases -->
```cpp
const auto ask = [](auto& net) { return door_state(net); };
net::testing::made_up_network net;
web::testing::server door(net, "https://door.example");
door.answer("/state", "open");
std::println("open:    {}", net::run(net, ask));
door.answer("/state", "", 500);
std::println("broken:  {}", net::run(net, ask));
door.answer("/state", std::string(9000, 'x'));
std::println("chatty:  {}", net::run(net, ask));
door.plays("/state", {step::says("what do you want?\r\n\r\n")});
std::println("strange: {}", net::run(net, ask));
door.plays("/state", {step::says("HTTP/1.1 200 OK\r\n"), step::unplugs()});
std::println("cut:     {}", net::run(net, ask));
```

<!-- output: examples/web_client_app_test.out -->
```text
open:    open
broken:  unknown
chatty:  unknown: its answer is longer than the program takes
strange: unknown: what it answered is not HTTP as this client understands it
cut:     unknown: it took too long
```

`requests()` has what came to the server. Link `vtr::network-testing` in the test. A
program without a time limit that waits for a silent server ends the whole test program,
with a line that says whom it waits for. The [guide of
net-linux](../../../hal/linux/net-linux/USAGE.md#testing-your-program) says why, and has
servers that speak no HTTP and a test that lasts an hour.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is good for a program that asks a web service now and then or many times, on Linux with
io_uring and on Windows.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "On Windows, https to a site whose authority Windows would have to fetch." breaks 4: a
  few good sites are refused there. Wanted: Windows may fetch it, beside the loop.
- "HTTP/2, proxies, cookies, compressed answers," breaks 4: a service that compresses
  whether asked or not cannot be read.
  Wanted: `text()` unpacks them.
