# web-client: ask a web service from a coroutine

A program wants the next trains from a web service. What it has is an address, as people
write it. Between that and the answer lie a name to look up, two families of addresses to
try, a certificate to check, redirects to follow and a time limit over all of them. Here
that is one line, `co_await web.get(address)`, and other work goes on while it waits. If
your program is made of threads and links libcurl already, that does the same and much
more: HTTP/2, proxies, cookies, compressed answers.

It runs on Linux with io_uring and on Windows. On Windows some https sites that Windows
itself trusts are refused: "its certificate is from nobody that is trusted here". Windows
loads some authorities only when its own check needs them, and the client does not ask for
them yet.

## A first program

The next trains from a station. The service speaks JSON.

<!-- example: examples/trains.cpp -->
```cpp
// The next trains from a station, as a web service gives them.
#include <cstdio>
#include <print>
#include <string>
#include <vector>
#include <vtr/json/json.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/uri/text.hpp>
#include <vtr/web/client.hpp>

using namespace vtr;
using namespace vtr::literals;

struct train {
  std::string to;
  int minutes = 0;
  static constexpr auto json = json::members();
};

task<void> show_trains(auto& net, std::string_view station) {
  web::client web(net);
  const auto page = uri::with_query("https://trains.example/next", {{"from", station}});
  auto answer = co_await web.get(page, {.within = 10_s});
  if (!answer.ok()) {
    std::println("no trains: {}", answer.reason()); // 404 Not Found
    co_return;
  }
  const auto text = co_await answer.text();
  if (const auto trains = json::read<std::vector<train>>(text))
    for (const train& next : *trains)
      std::println("{:>3} min  {}", next.minutes, next.to);
  else
    std::println("{}", json::explain(text, trains.error()));
}

int main(int argc, char** argv) try {
  if (argc != 2)
    return std::puts("usage: trains STATION"), 1;
  net::run([&](auto& net) { return show_trains(net, argv[1]); });
} catch (const failure& e) {
  std::println("trains.example: {}", e.what());
  return 1;
}
```

<!-- output: examples/trains.out -->
```text
$ trains Utrecht
  4 min  Rotterdam
 11 min  Groningen
$ trains Den Haag
1:29: value of the wrong type (/0/minutes)
  [{"to": "Delft", "minutes": "soon"}]
                              ^
$ trains Atlantis
no trains: 404 Not Found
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
  return net::run([&](auto& net) { return fetch(net, argv[1]); });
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
that turns the check off. A device that made its own certificate, without an authority,
cannot be asked over https yet.

A resolver of your own is one argument more, `web::client web(net, names, {...})`: any of
[`dns`](../dns/USAGE.md). `request("DELETE", address, "")` sends other methods.

A request and its body leave in one write as long as both fit into 16 KiB, so a small
report is one packet. A longer body follows its head.

A POST is never sent twice by the client. When it throws after the connection was made,
nobody knows whether the server has done what it asked for. A server can send it on to
another one with a redirect (307 or 308): the body goes there too, a password in a field
does not.

**The time limit.** `.within` covers everything until the head of the answer is there: the
lookup, the connection, the handshake and all redirects. It is 30 seconds unless you say
otherwise. `text()` has the same time again. A `read()` waits at most 30 seconds for the
next piece, or as long as you say with `.silence`; a whole film has no limit.

With an `io::cancel_token` as the last argument a call can be stopped at any of these
steps, and gives a `std::optional` that is then empty.

## Know what it costs

Three requests of one client for the same short page, and all that is allocated until the
page is read:

<!-- example: examples/web_client_cost.cpp#asked -->
```cpp
co_await measure(web, "http, a new connection:", "http://lab.example/");
co_await measure(web, "http, the one that was kept:", "http://lab.example/");
co_await measure(web, "https:", "https://www.lab.example/");
```

<!-- output: examples/web_client_cost.clang.out -->
```text
$ web_client_cost
the client: 376 bytes, an answer: 8
a secure connection: 59088 bytes
http, a new connection:      13 bytes, 24 blocks of the pool, 0 larger ones, 5 with new
http, the one that was kept: 13 bytes, 14 blocks of the pool, 0 larger ones, 0 with new
https:                       13 bytes, 38 blocks of the pool, 0 larger ones, 21 with new
```

That is Clang; GCC joins fewer coroutines into one frame and takes about twice as many
blocks for the same. Among the blocks are one buffer of 16 KiB while an answer comes and
two while a request goes out. A secure connection is 64 KiB of pages beside them, given
back when its answer has been read. The calls of `new` are the system's files: its name
servers, and for https its list of authorities, which are read anew for each connection.

An idle client holds no buffer, and up to four plain connections. A request uses one that
is at most 30 seconds old and closes those that are older, so they stay open while your
program asks for nothing; they go with the client. A connection over https is closed after
its answer, so the next request shakes hands again. So is a plain one after an answer
without a body, as to a HEAD.

## When it goes wrong

Everything that this library throws is a `web::error` with a text for people, as you saw
above. `web.host()` says whom the client was at then, which after a redirect is not whom
you asked. To act on one, ask for it:

- `e.is(web::error::timed_out)`: it took longer than `.within`. Try later.
- `web::error::no_such_name`, `nobody_answers`: the name is wrong, or the server is down.
- `web::error::local_name`: a name such as `grinder.local` belongs to a device on your own
  network, and [mdns](../mdns/USAGE.md) finds it.
- `web::error::cut_off`: the connection broke. What came of a body until then is only a
  part.
- `web::error::too_long`: `text()` would have been longer than its limit.
- a `vtr::authentication_failure`: do not try again; somebody has to look.
- a `vtr::invalid_argument`: the address, the method or a field is not one that can be
  sent. A line end in a field's value is refused, so a value from a stranger adds no
  fields.

**An address from a stranger** needs a look before you ask for it. The client goes where
the address and its redirects say, and that may be your router or a service on this
machine.

## Testing your program

Let the function take the client. A test then gives it one whose names are made up, and
answers itself:

<!-- example: examples/web_client_app_test.cpp#app -->
```cpp
// The program's own function. It takes the client, so that a test can give it one.
task<std::string> door_state(auto& web, std::string_view address) {
  try {
    auto answer = co_await web.get(address, {.within = 200_ms});
    if (!answer.ok())
      co_return "unknown";
    co_return std::string(co_await answer.text(16));
  } catch (const failure& e) {
    co_return std::string("unknown: ") + e.what();
  }
}
```

<!-- example: examples/web_client_app_test.cpp#server -->
```cpp
// Takes one request, and says `text`.
task<void> say(auto& net, auto& door, std::string text) {
  auto caller = co_await door.accept();
  std::byte request[1024];
  (void)co_await caller->read(lease::borrow(request));
  auto out = lease::borrow(std::as_writable_bytes(std::span(text)));
  out.set_region(0, static_cast<std::uint32_t>(text.size()));
  co_await io::write_all(*caller, std::move(out), {}, io::write_option::flush);
  co_await net.loop().sleep_for(300_ms); // longer than the program waits
}

task<std::string> door_state_when(auto& net, std::string text) {
  constexpr auto here = io::ipv6_address::from_groups(0, 0, 0, 0, 0, 0, 0, 1);
  auto door = net.listen({here, 0});
  net.loop().spawn(say(net, door, std::move(text)));
  net::testing::made_up_names names(net.loop(), {{"door.example", here}});
  web::client web(net, names);
  const auto port = std::to_string(door.local_endpoint().port());
  const std::string state = co_await door_state(web, "http://door.example:" + port + "/state");
  co_await net.loop().sleep_for(400_ms); // `say` still uses the door
  co_return state;
}
```

<!-- example: examples/web_client_app_test.cpp#cases -->
```cpp
const auto when = [](std::string text) {
  return net::run([&](auto& net) { return door_state_when(net, text); });
};
std::println("open:    {}", when("HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\nopen"));
std::println("broken:  {}", when("HTTP/1.1 500 Oh\r\nContent-Length: 0\r\n\r\n"));
std::println("silent:  {}", when(""));
std::println("strange: {}", when("what do you want?\r\n\r\n"));
std::println("chatty:  {}", when("HTTP/1.1 200 OK\r\nContent-Length: 9000\r\n\r\n"));
```

<!-- output: examples/web_client_app_test.out -->
```text
open:    open
broken:  unknown
silent:  unknown: it took too long
strange: unknown: what it answered is not HTTP as this client understands it
chatty:  unknown: its answer is longer than the program takes
```

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is good for a program that asks a service now and then, on Linux with io_uring. For
many requests to one https server it is slow, as each one shakes hands. On Windows it
does not reach every https site.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "On Windows some https sites that Windows itself trusts are refused" breaks 4: whether a
  service can be asked depends on what the computer did before. Wanted: Windows is asked
  for the authority that is missing.
- "Keeping an https connection for the next request." breaks 3: each request over https
  makes a connection and a handshake. Wanted: it is kept, as a plain one is.
- "Bodies that are sent in pieces." breaks 4: what a POST sends has to lie in memory
  whole. Wanted: `web.post(address, file)`.
- `out.set_region(0, static_cast<std::uint32_t>(text.size()));` breaks 4: a test writes a
  small server by hand. Wanted: `web::testing::server says(net, "open");`.
- "HTTP/2, proxies, cookies, compressed answers," breaks 4: a service that compresses
  whether asked or not cannot be read.
  Wanted: `text()` unpacks them.
