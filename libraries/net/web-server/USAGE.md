# web-server: a web page or an API inside your own program

Your program knows something that people want to see, or does something that they want to
change: a lamp, a kettle, the state of a long job. With one call it also serves that over
the web, in the same thread and with the same objects, so there is nothing to lock and
nothing to install beside it. It serves this machine alone until you say otherwise, and
Ctrl-C ends it after the last answer. For a site made of files, or one with a certificate
that every browser trusts, put a finished server such as nginx or Caddy in front, or use
that alone.

It runs on Linux with io_uring and on Windows.

## A first program

A lamp that can be asked and switched:

<!-- example: examples/porch_lamp.cpp -->
```cpp
// Serves the lamp on the porch to this machine.
#include "porch.hpp"

#include <print>
#include <vtr/net/system_network.hpp>
#include <vtr/web/serve.hpp>

int main() try {
  house home;
  net::run([&](auto& net) { return web::serve<lamp_api>(net, home); });
} catch (const failure& e) { // the port is taken
  std::println(stderr, "{}", e.what());
  return 1;
}
```

What the lamp does, and at which addresses, stands in a header, so that a test can have it
too:

<!-- example: examples/porch.hpp -->
```cpp
// The lamp on the porch: GET /porch, PUT /porch/on, PUT /porch/off. The programs that serve it
// include this, and so does their test.
#pragma once

#include <string_view>
#include <vtr/web/results.hpp>
#include <vtr/web/routes.hpp>

using namespace vtr;

struct house {
  bool porch = false;
};

std::string_view porch(const house& home) { return home.porch ? "on\n" : "off\n"; }

web::no_content_t turn_on(house& home) {
  home.porch = true;
  return web::no_content();
}
web::no_content_t turn_off(house& home) {
  home.porch = false;
  return web::no_content();
}

struct lamp_api : web::routes<web::get<"/porch", porch>, web::put<"/porch/on", turn_on>,
                              web::put<"/porch/off", turn_off>> {};
```

<!-- output: examples/porch_lamp.out -->
```text
$ ./porch_lamp &
serving on http://127.0.0.1:8080/porch
$ curl localhost:8080/porch
off
$ curl -X PUT localhost:8080/porch/on
$ curl localhost:8080/porch
on
$ curl localhost:8080/cellar
Not Found
$ ./porch_lamp
port 8080 is in use: by another program, or this one runs already
the port is taken: end the program that has it. To change this program instead, give it another port in its source: web::port{8081}
$ fg
./porch_lamp
^C
```

A handler is a function. It gets the program's own `house` because it names it as a
parameter, and what it returns is the answer. [`web`](../web/USAGE.md) has the rest of
what a route can take and give: parts of the path, a query, JSON, events that go on.

Link `vtr::web-server` and `vtr::net-system`, the network of the system you build for.

**A front page.** Whoever types the address and nothing behind it asks for `/`. This table
has nothing there, so the server leads the browser to its first page: the first GET that
needs no more than its address and has no `web::filter` before it, here `/porch`, which is
also the address in the server's line. Give the table a `web::get<"/", ...>` when you have
something better to show.

**The port is taken?** The line before the error says which one. The server does not move
to another by itself: people have its address in a bookmark, and a firewall has its port.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Open it as lamp.local

Nobody wants to look up the address of a lamp. With one word more everybody at home opens
it by its name:

<!-- example: examples/porch_lamp_name.cpp -->
```cpp
// The lamp on the porch, which everybody at home opens as http://lamp.local:8080/porch.
#include "porch.hpp"

#include <print>
#include <vtr/net/system_network.hpp>
#include <vtr/web/found_as.hpp>
#include <vtr/web/serve.hpp>

int main() try {
  house home;
  net::run([&](auto& net) {
    return web::serve<lamp_api>(net, home, web::from_everywhere{}, web::found_as{"lamp"});
  });
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
```

<!-- output: examples/porch_lamp_name.out -->
```text
$ ./porch_lamp_name &
serving on http://127.0.0.1:8080/porch and for other machines
serving on http://lamp.local:8080/porch
$ curl http://lamp.local:8080/porch
off
$ curl -X PUT http://lamp.local:8080/porch/on
$ curl http://lamp.local:8080/porch
on
$ fg
./porch_lamp_name
^C
```

Phones and computers find such a name by themselves: nothing is installed on them, and no
router is set up. Programs that list the web servers around show "lamp" too.

- **Another computer is called lamp?** Then this one is found as `lamp-2.local`, and says
  so: `serving on http://lamp-2.local:8080/porch (another machine is called lamp)`.
- **No name to be had?** The server says why, with an address that works meanwhile, and
  goes on serving and trying: `no name lamp.local: another program on this machine keeps
  UDP port 5353 for itself. Open http://192.168.1.5:8080/porch`.
- **The computer keeps its own name.** This one is the server's, and goes with it. If you
  ask for the computer's own name, the server first waits seven seconds whether the
  computer answers for it itself, and says so.
- **Some networks keep their devices apart,** as those for guests often do, and a firewall
  may ask or refuse. The name is told there too, and nobody gets through. Windows asks
  when the program is first started: choose "Allow".
- **A website cannot come in by a name of its own** that points to your computer: with
  `web::found_as` the server answers to addresses, and to names that only a network at
  home has, as `lamp.local`, `lamp.lan` and `lamp`. If people open it by another name, add
  `web::called{"lamp.example"}`.
- **On a computer with a VPN or containers** the name is on the cable and the wireless
  alone. `web::found_as{"lamp", {.only = "eth0"}}` names one link, whatever it is.

It is http, without a password: everybody on your network can read along and switch the
lamp. The next section has it encrypted, and works with a name as well: the certificate is
then for `lamp.local` too, and for `lamp-2.local` to `lamp-9.local`, should others be
called lamp.

## Let the phones in the house use it, over https

`web::from_everywhere` lets other machines in. Then nobody should read along, so
`web::https` comes with it. No authority has to sign anything: the server makes a
certificate of its own, and keeps it with its key in a file.

<!-- example: examples/porch_lamp_https.cpp -->
```cpp
// The lamp on the porch for the phones in the house, over https, with a key that stays.
#include "porch.hpp"

#include <cstdio>
#include <print>
#include <vtr/net/system_network.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/serve.hpp>

int main(int argc, char** argv) try {
  if (argc != 2)
    return std::puts("usage: porch_lamp_https NAME-OR-ADDRESS-OF-THIS-MACHINE"), 1;
  house home;
  net::run([&](auto& net) {
    return web::serve<lamp_api>(net, home, web::from_everywhere{}, web::called{argv[1]},
                                web::https{.credentials = web::kept_in("porch.key")});
  });
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
```

<!-- output: examples/porch_lamp_https.out -->
```text
$ ./porch_lamp_https 10.0.0.7 &
its certificate is its own, so browsers ask before they trust it: SHA-256 ...
in a browser's details of the certificate it begins with ... and ends with ...
serving on https://127.0.0.1:8080/porch and for other machines
$ curl http://10.0.0.7:8080/porch
This server speaks https: write https:// before the address.
$ curl https://10.0.0.7:8080/porch 2>&1 | head -1
curl: (60) SSL certificate problem: self...signed certificate
$ openssl s_client -connect 10.0.0.7:8080 </dev/null 2>/dev/null | openssl x509 >porch.pem
$ curl --cacert porch.pem https://10.0.0.7:8080/porch
off
$ fg
./porch_lamp_https 10.0.0.7
^C
$ ./porch_lamp_https 10.0.0.7 &
its certificate is its own, so browsers ask before they trust it: SHA-256 ...
in a browser's details of the certificate it begins with ... and ends with ...
serving on https://127.0.0.1:8080/porch and for other machines
$ curl --cacert porch.pem https://10.0.0.7:8080/porch
off
$ ls -l porch.key | cut -c1-10
-rw-------
$ fg
./porch_lamp_https 10.0.0.7
^C
```

- **A browser warns the first time,** because nobody vouches for this certificate. It
  shows the fingerprint that the server has printed. If they are the same, going on is
  safe, and the browser remembers it.
- **The file `porch.key` is the server.** Whoever has it can pose as this server. Where
  others on the machine can read or change it, the server says so at its start, and what
  to type against it. Back it up, or remove it to begin anew; then the browsers ask again.
- **Give the file's whole path** in a program that is not always started from the same
  folder. Servers with the same names in `web::called` may share one file, and are the
  same server to a browser then; others get a file each. A link by that name is followed,
  until the server has to write a new certificate: then the new file takes the link's
  place.
- **`web::called` names the server** as people write it: a name, or this machine's
  address, `fd00::7` with or without brackets. With other names at the next start, or in
  another order, the key stays, but the certificate is made anew, and browsers ask once
  more.
- **Say how many you let in** with `web::limits{.connections = 200}`. Without it a crowd
  can take all memory, or on Linux all descriptors that the system allows the program. The
  server then says so in a line, with what raises that limit, and who comes waits. One
  machine is crowd enough: a client that connects and says nothing keeps its place for 30
  seconds (`web::times::silence`). Who comes when the places are taken is told so over
  http; over https the connection is closed. With `web::h2` a connection carries many
  requests, so it takes [a second number](#answer-everything-that-a-page-asks-at-once). To
  choose a number, this is about what one connection takes (Linux, Clang):

  | One connection | http | https |
  |---|---|---|
  | waits | 12 KiB | 30 KiB |
  | keeps back the end of a body of 64 KiB | 96 KiB | 122 KiB |

- **A program that asks this server** trusts it, and nobody else, by the fingerprint that
  the server printed: `web::client web(net, {.exactly = "SHA-256 AB:CD:..."})`, with all
  of it ([web-client](../web-client/USAGE.md)). After a new certificate it is another one.

**With `web::from_everywhere` it is everybody.** Without a password, which the next
section adds, whoever reaches the port may switch the lamp. In a home behind a router that
is your family and your guests; on a machine with a public address it is the world.
Without it, it is still every program on this machine, those of its other users too.

**One address of several.** A machine that is in your home's network and in another one
serves the home alone with `web::at{"10.0.0.7:8443"}`, or `web::at{"[fd00::7]:8443"}`, in
place of `web::from_everywhere` and `web::port`. A program that is told on its command
line where to serve gives that text: `web::at{std::string_view(argv[1])}`. Who reaches the
address is let in, so `127.0.0.1` is for this machine alone, and `0.0.0.0` is every
address that it has, IPv6 too. If the machine has not got the address, or not yet, the
server does not start and says so.

**Pages of other websites** are open in the same browser as yours. What they may do here:

- Change something with a PUT, POST or DELETE: no, that is a 403. Your own page may, when
  it was opened at the name or address, and the port, that it asks. If it comes from
  another name or port, or through another server in front of this one, put its name in
  `web::called`. A server for this machine alone also takes changes from every page that
  this machine itself serves, at any port.
- Send a GET: yes, so a GET must change nothing. The browser does not show them the
  answer.
- Come under a name of their own that points to your machine, and read your answers: not
  on a server for this machine alone, which answers to `localhost`, to addresses and to
  the names in `web::called`, and to others with a 421. Nor on one with `web::found_as`,
  which knows its name; if your router has another name for the machine, `lamp.fritz.box`
  say, who opens that gets a link to `http://lamp.local`, and a line on the console gives
  you the `web::called` that allows it. Another one for everybody cannot tell such a name
  from yours; over https the browser stops at the certificate.

A device without files keeps its key in flash or on a disk: `web::kept_in(place)`, with a
place of [`kept`](../../storage/kept/USAGE.md).

## Serve strangers, with a certificate that they believe

A machine with a name in the DNS gets a certificate that every browser believes, from an
authority such as Let's Encrypt. [certbot](https://certbot.eff.org/) asks for it, and
writes two files, usually to `/etc/letsencrypt/live/` and the name. The server takes both.

<!-- example: examples/porch_lamp_signed.cpp -->
```cpp
// The lamp on the porch for the whole world, with the certificate that an authority signed.
#include "porch.hpp"

#include <cstdio>
#include <print>
#include <vtr/net/system_network.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/serve.hpp>

int main(int argc, char** argv) try {
  if (argc != 4)
    return std::puts("usage: porch_lamp_signed NAME fullchain.pem privkey.pem"), 1;
  house home;
  net::run([&](auto& net) {
    return web::serve<lamp_api>(net, home, web::from_everywhere{}, web::called{argv[1]},
                                web::https{.credentials = web::from_files(argv[2], argv[3])});
  });
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
```

<!-- output: examples/porch_lamp_signed.out -->
```text
$ ./porch_lamp_signed lamp.example.org fullchain.pem privkey.pem &
its certificate is for lamp.example.org, until ...
serving on https://127.0.0.1:8080/porch and for other machines
$ curl --cacert root.pem --resolve lamp.example.org:8080:10.0.0.7 https://lamp.example.org:8080/porch
off
$ fg
./porch_lamp_signed lamp.example.org fullchain.pem privkey.pem
^C
$ ./porch_lamp_signed lamp.example.org fullchain.pem old.pem
old.pem, line 1: this key does not belong to the certificate: each new certificate has a key of its own, so take both files from one place
the certificate or the key that this server was given cannot be used: a line before this says which, and why
$ chmod 644 privkey.pem
$ ./porch_lamp_signed lamp.example.org fullchain.pem privkey.pem
privkey.pem holds the server's key, and others on this machine can read it: chmod 600 helps, or another owner or disk if that changes nothing
others on this machine can read or change the server's private key: the line before this says what helps
```

- **A pair that nobody would believe does not start.** The line says which of the two
  files it is and what helps: when one is missing, or something else than it should be;
  when the key is another certificate's; when the certificate has ended.
- **The key is for its owner's eyes.** If others on the machine can read or change its
  file, the server does not start. A group's right to read it counts too, as with Debian's
  group `ssl-cert`: give the server a copy of its own. certbot's files are for root alone,
  and the server should not run as root, so it needs a copy there as well:
  [the next part](#copy-certbots-files-for-the-server) has a script for it.
- **After a new certificate, start the server again.** It reads the files once. One from
  Let's Encrypt is good for 90 days at most, and the server says at its start until when,
  and whether it should have a newer one by now. A server that runs past that day goes on,
  and browsers warn.
- **The key is one on the curve P-256,** which is what certbot makes unless told
  otherwise. An RSA key is refused with what to ask for: `--key-type ecdsa`.
- **Names that the certificate lacks are told at the start.** Give the server's names in
  `web::called`, so that it can compare them.
- **A chain with a gap is told at the start.** Browsers often find a missing certificate
  themselves, and curl and most programs do not. Give the file with the whole chain,
  `fullchain.pem`, and not `cert.pem`.
- **Browsers look for https at port 443.** `web::port{443}` is not for everybody on Linux:
  `setcap cap_net_bind_service=+ep` and the program's path lets it have such a port.
- **A machine without files** gives the texts: `web::from_pem(chain, key)`. If they are
  built into the program, whoever has the program has the key.

In a test, `net.certificate_for("lamp.example.org")` of a
[`made_up_network`](../network-testing/README.md) gives both texts, and its clients
believe them.

### Copy certbot's files for the server

certbot renews a certificate by itself, and then runs, as root, each program that lies in
`/etc/letsencrypt/renewal-hooks/deploy/`. This one gives the server its own copy and
starts it again. Save it there as `lamp`, change the names at its top to yours, make it
executable with `chmod +x`, and run it once by hand as its first lines say:

<!-- example: examples/copy_certificate.sh -->
```sh
#!/bin/sh
# Gives the server its own copy of a new certificate, and starts it again. certbot runs this after
# each renewal. The first time, for the certificate that is there already, you do:
#   sudo RENEWED_LINEAGE=/etc/letsencrypt/live/lamp.example.org \
#        /etc/letsencrypt/renewal-hooks/deploy/lamp
set -e
name=lamp.example.org # the certificate's
user=lamp             # whom the server runs as
folder=/etc/lamp      # for the copies
service=lamp          # what systemd calls the server

[ "${RENEWED_LINEAGE##*/}" = "$name" ] || exit 0 # another certificate of this machine
install -d -m 700 -o "$user" "$folder"
install -m 600 -o "$user" "$RENEWED_LINEAGE/fullchain.pem" "$RENEWED_LINEAGE/privkey.pem" "$folder"
systemctl restart "$service"
```

The files for `web::from_files` are then `/etc/lamp/fullchain.pem` and
`/etc/lamp/privkey.pem`.

## Let in only who has the password

The lamp as those who live there use it: by its name, over https, with a password. This is
[`porch_lamp_home.cpp`](examples/porch_lamp_home.cpp):

<!-- example: examples/porch_lamp_home.cpp -->
```cpp
// The lamp on the porch for those who live here: https://lamp.local:8080/porch, with a password.
#include "porch.hpp"

#include <print>
#include <vtr/net/system_network.hpp>
#include <vtr/web/found_as.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/password.hpp>
#include <vtr/web/serve.hpp>

int main() try {
  house home;
  net::run([&](auto& net) {
    return web::serve<lamp_api>(net, home, web::from_everywhere{}, web::found_as{"lamp"},
                                web::https{.credentials = web::kept_in("porch.key")},
                                web::password{.kept = web::kept_in("porch.password")});
  });
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
```

<!-- output: examples/porch_lamp_home.out -->
```text
$ ./porch_lamp_home &
its certificate is its own, so browsers ask before they trust it: SHA-256 ...
in a browser's details of the certificate it begins with ... and ends with ...
the password is ... It stays in porch.password
serving on https://127.0.0.1:8080/porch and for other machines
serving on https://lamp.local:8080/porch
$ openssl s_client -connect localhost:8080 </dev/null 2>/dev/null | openssl x509 >porch.pem
$ curl --cacert porch.pem https://lamp.local:8080/porch
This server asks for its password, which the program showed at its first start, and keeps
in a file.
A program sends it with each request, as curl does with: -u :PASSWORD
$ curl --cacert porch.pem -u :$(cat porch.password) https://lamp.local:8080/porch
off
$ fg
./porch_lamp_home
^C
$ ./porch_lamp_home &
its certificate is its own, so browsers ask before they trust it: SHA-256 ...
in a browser's details of the certificate it begins with ... and ends with ...
the password is in porch.password
serving on https://127.0.0.1:8080/porch and for other machines
$ fg
./porch_lamp_home
^C
```

The server makes the password and shows it at its first start. A browser gets a small page
that asks for it, and then opens what was wanted, or the first page when that address has
more than 150 characters. It is not asked again for 400 days, also
when the lamp starts anew. Your handlers never see a request without the password.
Capitals and small letters are the same, and the hyphens may be left out.

- **The password lies in the file `porch.password`,** a line of text that you can read
  again. If you missed the line on the console, look there. To change it, remove the file
  and start again: then every browser is asked anew. Without `.kept` each start makes a
  new one.
- **Write no password of your own into the file.** Anybody may try as many as they like,
  which is safe only because nobody guesses twelve random characters. The console says
  when somebody tries, once a minute at most.
- **Tell people the name, not the address.** Browsers send what they keep of a password to
  whatever machine has the address, and next month that may be another one. This matters
  most without https, where nothing tells the two apart.
- **On the computer that runs the server, use its name too,** and not `localhost`, when
  you go without https: a browser sends what it keeps for `localhost` to every program
  there that serves a page, and a link on any website can make it do so.
- **When you add https later, remove the password's file once.** Whoever listened before
  has the old one.
- **It is one password for all.** To shut one guest out, change it for everybody.
- **A 431 with the right password** means that the browser keeps over 8 KB of cookies for
  this name, most of them of other programs on the same machine. Remove them there.
- **On a device with little memory set `web::limits{.connections = ...}`.** Those without
  the password do not count in `.requests`, so that they take no place from who has it.
- **No cache keeps your pages,** since the server adds `Cache-Control: private, no-cache`.
  A handler that sets the field itself, for a picture that may be kept, has its way.

**A program** sends the password with each request, as `curl` does above. `wget` needs
`--auth-no-challenge` as well.

**Without https** others on the network can read the password on its way, so the server
does not compile with `web::from_everywhere` and `web::password` alone. If that is good
enough for you, say `web::password_over_http` in place of `web::password`.

**On Windows** the firewall asks at the first start whether others may reach the program.
"Allow" is the right answer. After "Cancel" the server runs, this computer opens it, and
nobody else does; Windows does not ask again. To undo that, open "Allow an app through
Windows Firewall" in the settings, press "Change settings", and tick the program.

## Tell your customers apart

One password is one lock for all. Where each person has something of their own, a filter
finds out who asks, and the handlers behind it get that person:

<!-- example: examples/bills.cpp -->
```cpp
// A shop's prices for everybody, and each customer's bill for that customer alone:
//   GET /prices    GET /me/bill, with "Authorization: Bearer <the customer's token>"
#include <array>
#include <print>
#include <span>
#include <string_view>
#include <vtr/crypto/bytes.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/web/bind.hpp>
#include <vtr/web/serve.hpp>

using namespace vtr;

struct customer {
  std::string_view name, bill;
};
struct account {
  std::string_view token;
  customer owner;
};
struct shop {
  std::array<account, 2> accounts{{{"q8Zr2vLw", {"Ann", "Ann: 12.50\n"}}, // from a database
                                   {"m3Xk9tPb", {"Bob", "Bob: 7.00\n"}}}};
};

// The filter: which customer asks, or the answer 401.
web::result<customer, web::unauthorized_t<"Bearer">> who_asks(const shop& s,
                                                              web::field<"authorization"> given) {
  constexpr std::string_view scheme = "Bearer ";
  if (!given.value.starts_with(scheme))
    return web::unauthorized<"Bearer">();
  const auto token = std::as_bytes(std::span(given.value.substr(scheme.size())));
  for (const account& each : s.accounts)
    if (crypto::equal(token, std::as_bytes(std::span(each.token)))) // its time tells no guesser
      return each.owner;
  return web::unauthorized<"Bearer">();
}

std::string_view prices() { return "lamp: 12.50\n"; }
std::string_view bill(const customer& asking) { return asking.bill; }

struct shop_api : web::routes<web::get<"/prices", prices>,
                              web::group<"/me", web::filter<who_asks>, // before all in this group
                                         web::get<"/bill", bill>>> {};

int main() try {
  const shop corner;
  net::run([&](auto& net) { return web::serve<shop_api>(net, corner); });
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
```

<!-- output: examples/bills.out -->
```text
$ ./bills &
serving on http://127.0.0.1:8080/prices
$ curl localhost:8080/prices
lamp: 12.50
$ curl -H "Authorization: Bearer q8Zr2vLw" localhost:8080/me/bill
Ann: 12.50
$ curl -H "Authorization: Bearer m3Xk9tPb" localhost:8080/me/bill
Bob: 7.00
$ curl localhost:8080/me/bill
Unauthorized
$ curl -H "Authorization: Bearer q8Zr2vL" localhost:8080/me/bill
Unauthorized
$ fg
./bills
^C
```

`who_asks` runs before each route of its group. Either it returns a customer, whom every
handler there can take as a parameter, or its answer goes out and no handler runs. A route
that you add to the group later has the same guard. `/prices` stands outside, so everybody
sees it.

A token is as good as a password to whoever hears it: serve other machines over
[https](#let-the-phones-in-the-house-use-it-over-https). Make each
token of 16 bytes or more from `net.entropy()`, not a short one as here. The table works
with `net::run_on_every_core` as it is, because the shop is `const`.

## Go on with your own work meanwhile

A kettle warms its water whether or not somebody asks. Both run in the same thread, and
the first one to end ends the other. This is the middle of
[`kettle.cpp`](examples/kettle.cpp):

<!-- example: examples/kettle.cpp#beside -->
```cpp
// The program's own work, which a real kettle does with a heater and a thermometer.
task<void> keep_warm(exec::executor& loop, kettle& it, io::cancel_token stop) {
  while (co_await loop.sleep_for(100_ms, stop))
    it.celsius += (it.celsius < it.wanted) - (it.celsius > it.wanted);
}

task<void> run_kettle(auto& net, kettle& it) {
  co_await exec::when_any(
      [&](auto stop) {
        return web::serve<kettle_api>(net, it, web::limits{.connections = 50, .body_bytes = 200},
                                      stop);
      },
      [&](auto stop) { return keep_warm(net.loop(), it, stop); });
}
```

<!-- output: examples/kettle.out -->
```text
$ ./kettle &
serving on http://127.0.0.1:8080/kettle
$ curl localhost:8080/kettle
{"celsius":20,"wanted":20}
$ curl -X PUT --json '{"wanted": 23}' localhost:8080/kettle
{"celsius":20,"wanted":23}
$ curl localhost:8080/kettle
{"celsius":23,"wanted":23}
$ curl -X PUT --json '{"wanted": 120}' localhost:8080/kettle
Unprocessable Content
$ fg
./kettle
^C
off, at 23 degrees
```

`web::serve` returns when Ctrl-C has been pressed and the last answer is out, so the line
behind `net::run` is the place for a last word. A second Ctrl-C skips it: what must not be
lost is saved when it changes. To end the server from your program, let
the work beside it return: `when_any` then stops the server through `stop`, and the open
requests still get their answers. The options and `stop` can stand in any order.

**One thread serves all**, unless you [use every core](#use-every-core). A handler that
computes for a second holds up everybody for that second, and so does your own work beside
the server. One that waits, for a file or another server, is a coroutine and holds up
nobody; what it knew of your objects may have changed when it goes on. Give what it waits
for its `io::cancel_token`, a parameter as the others, or the server's end waits for it.

**Say what is too much.** `web::limits` has no limit on connections and requests unless
you set one. Here the fifty-first connection is told to come back later, and a body of
more than 200 bytes is refused before the handler sees it. `web::times` says how long the
server waits for whom, and `web::port{80}` where it serves. One of these times bounds less
than it seems: `sending`, 30 seconds, begins again with each piece of an answer that the
client takes. A client that takes a few bytes every 29 seconds keeps the answer in memory,
and its connection, for as long as it likes. So set `connections` where strangers come.

**What it costs.** A program that does not name `web::https` links nothing of TLS. A
connection that waits takes 6.4 KiB of memory with GCC and 12.0 KiB with Clang, and half a
KiB more after its first request. It reads into a buffer of 16 KiB of which only the used
pages count, and gives it back when nobody has asked anything for a second
(`web::times::quiet`). Over https each connection has 72 KiB more, of which 64 go back
then too. So a server can have tens of thousands of clients that are mostly quiet. While a
request is answered it
also holds 4 KiB for the answer, and what its handler takes from the request's arena: a
long answer is there whole until the client has read it. A body is there whole too before
the handler sees it, on every route. A client that keeps back the last byte of a body of
64 KiB, the most without `web::limits{.body_bytes = ...}`, holds 100 KiB for as long as
`web::times::body` lets it.

## Say no in your own form

An answer that says no is a line of text, `Not Found`. An API that speaks JSON says it in
JSON, once for all: an object with `answer_refusal`, given to `web::serve`, makes the body
of each. This is most of [`box_office.cpp`](examples/box_office.cpp):

<!-- example: examples/box_office.cpp#refusals -->
```cpp
struct refusal {
  std::string_view error;
  static constexpr auto json = json::members();
};

// Asked for the body of every answer that says no.
struct in_one_form {
  static refusal answer_refusal(const web::refused& why) noexcept {
    if (!why.word.empty()) // of an outcome below
      return {why.word};
    switch (why.status) {
    case 404:
      return {"not_found"};
    case 413:
      return {"too_large"};
    default:
      return {why.status < 500 ? "bad_request" : "try_later"};
    }
  }
};

web::result<play, web::not_found_t> look(const theater& house, std::uint32_t id) {
  if (id >= std::size(house.plays))
    return web::not_found();
  return house.plays[id];
}

using sold_out = web::status_of<409, "sold_out">;
using not_yet_open = web::status_of<409, "not_yet_open">;

web::result<play, web::not_found_t, sold_out, not_yet_open> sell(theater& house, std::uint32_t id,
                                                                 const order& wanted) {
  if (id >= std::size(house.plays))
    return web::not_found();
  play& it = house.plays[id];
  if (!it.open)
    return not_yet_open{};
  if (it.seats_left < wanted.seats)
    return sold_out{};
  it.seats_left -= wanted.seats;
  return it;
}

struct theater_api
    : web::routes<web::get<"/plays/{id}", look>, web::post<"/plays/{id}/tickets", sell>> {};

int main() try {
  theater house;
  const in_one_form refusals;
  net::run([&](auto& net) { return web::serve<theater_api>(net, house, refusals); });
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
```

<!-- output: examples/box_office.out -->
```text
$ ./box_office &
serving on http://127.0.0.1:8080/
$ curl localhost:8080/plays/0
{"name":"Hamlet","seats_left":3,"open":true}
$ curl --json '{"seats": 2}' localhost:8080/plays/0/tickets
{"name":"Hamlet","seats_left":1,"open":true}
$ curl --json '{"seats": 2}' localhost:8080/plays/0/tickets
{"error":"sold_out"}
$ curl --json '{"seats": 2}' localhost:8080/plays/1/tickets
{"error":"not_yet_open"}
$ curl --json '{"seats": "two"}' localhost:8080/plays/0/tickets
{"error":"bad_request"}
$ curl localhost:8080/films
{"error":"not_found"}
$ fg
./box_office
^C
```

The server's own refusals go through it too, those of a request that nobody can read or
that finds no room. The few that do not are in
[`web`'s guide](../web/USAGE.md#when-it-goes-wrong). To answer with another status, return
`web::with_status{400, refusal{"bad_request"}}`. The function is `noexcept` and `const`,
and is asked by all connections: it chooses words, and leaves the work to the handlers.

## Answer everything that a page asks at once

A page about a greenhouse asks for forty beds. A browser has six connections to a server
over HTTP/1.1, so the seventh request waits until one of them is free. With `web::h2{}` in
the call (`vtr/web/h2.hpp`), a browser that comes over https sends all forty over one
connection. The routes and handlers stay as they are. From
[`greenhouse.cpp`](examples/greenhouse.cpp):

<!-- example: examples/greenhouse.cpp#serve -->
```cpp
struct greenhouse_api : web::routes<web::get<"/", page>, web::get<"/beds/{id}", look>> {};

int main(int argc, char** argv) try {
  if (argc != 2)
    return std::puts("usage: greenhouse NAME-OR-ADDRESS-OF-THIS-MACHINE"), 1;
  const greenhouse house;
  net::run([&](auto& net) {
    return web::serve<greenhouse_api>(
        net, house, web::h2{}, web::from_everywhere{}, web::called{argv[1]},
        web::https{.credentials = web::kept_in("greenhouse.key")},
        web::limits{.connections = 200, .requests_per_connection = 50});
  });
```

<!-- output: examples/greenhouse.out -->
```text
$ ./greenhouse 10.0.0.7 &
its certificate is its own, so browsers ask before they trust it: SHA-256 ...
in a browser's details of the certificate it begins with ... and ends with ...
serving on https://127.0.0.1:8080/ and for other machines
$ openssl s_client -connect 10.0.0.7:8080 </dev/null 2>/dev/null | openssl x509 >house.pem
$ curl --cacert house.pem https://10.0.0.7:8080/beds/2
{"id":2,"water":34}
$ curl --parallel --cacert house.pem 'https://10.0.0.7:8080/beds/[0-39]' -o /dev/null -w 'HTTP/%{http_version}, new connections: %{num_connects}\n' | sort | uniq -c
     39 HTTP/2, new connections: 0
      1 HTTP/2, new connections: 1
$ curl --parallel --http1.1 --cacert house.pem 'https://10.0.0.7:8080/beds/[0-39]' -o /dev/null -w 'HTTP/%{http_version}, new connections: %{num_connects}\n' | sort | uniq -c
     40 HTTP/1.1, new connections: 1
$ fg
./greenhouse 10.0.0.7
^C
```

- **Who doesn't know HTTP/2 gets HTTP/1.1,** at the same port. Browsers want https for
  HTTP/2. Without `web::https` it is for programs that are told to begin with it, as
  `curl --http2-prior-knowledge` is.
- **Pages that listen for events** gain the most: over HTTP/1.1 a browser with six such
  streams open, in all its tabs together, has no connection left for anything else.
- **Say how many requests one connection may bring.** Without `.requests_per_connection`
  it is 100 at once on each connection. The 200 connections allowed here could then bring
  20,000 requests at the same moment, and each takes 8 KiB, its body, and what your
  handler holds. With 50 it is half of that. Browsers and curl are told the number, and
  wait with the next request until an answer has come. `web::limits{.requests = 1000}` is
  for all clients together, and answers what is over it with a 503.
- **A connection takes more memory:** about 110 KiB while it is open, beside what https
  needs.

## Answer people whose network loses packets

Somebody on the way to a bus has a telephone with a bad connection. Over TCP a packet that
is lost holds up every answer behind it, over HTTP/3 the one that it belongs to. With
`web::h3{}` in the call (`vtr/web/h3.hpp`) the server speaks that too. From
[`next_bus.cpp`](examples/next_bus.cpp):

<!-- example: examples/next_bus.cpp#serve -->
```cpp
struct bus_api : web::routes<web::get<"/stops/{id}", leaves>> {};

int main(int argc, char** argv) try {
  if (argc != 4)
    return std::puts("usage: next_bus NAME fullchain.pem privkey.pem"), 1;
  const timetable today;
  net::run([&](auto& net) {
    return web::serve<bus_api>(net, today, web::h2{}, web::h3{}, web::from_everywhere{},
                               web::called{argv[1]},
                               web::https{.credentials = web::from_files(argv[2], argv[3])});
  });
```

<!-- output: examples/next_bus.out -->
```text
$ ./next_bus bus.example.org fullchain.pem privkey.pem &
its certificate is for bus.example.org, until ...
serving on https://127.0.0.1:8080/ and for other machines
$ curl --cacert root.pem --resolve bus.example.org:8080:10.0.0.7 --alt-svc seen https://bus.example.org:8080/stops/1 -w ' over HTTP/%{http_version}\n'
{"line":17,"minutes":5} over HTTP/2
$ curl --cacert root.pem --resolve bus.example.org:8080:10.0.0.7 --alt-svc seen https://bus.example.org:8080/stops/1 -w ' over HTTP/%{http_version}\n'
{"line":17,"minutes":5} over HTTP/3
$ curl --cacert root.pem --resolve bus.example.org:8080:10.0.0.7 --http3-only https://bus.example.org:8080/stops/1 -w ' over HTTP/%{http_version}\n'
{"line":17,"minutes":5} over HTTP/3
$ fg
./next_bus bus.example.org fullchain.pem privkey.pem
^C
```

- **A client comes over TCP first.** That answer tells it of HTTP/3, and its next
  connection goes there. One that doesn't know HTTP/3, or finds no way through, stays with
  HTTP/2 or HTTP/1.1.
- **Let UDP through your firewall,** at the same number as the TCP port. If it doesn't,
  everything works and nobody gets HTTP/3. The last command above shows which it is.
- **Browsers want a certificate that an authority signed.** With the server's own they
  stay with HTTP/2, also after somebody has told them to go on. You can try HTTP/3 with
  such a server all the same: `curl --http3-only --insecure` and its address.
- **curl needs HTTP/3 built in,** which the one of many systems has not: `curl --version`
  lists `HTTP3` among its features when it has.
- **Each connection takes some 110 KiB,** 1.1 GB for 10,000 clients, and there are as many
  as there is memory for. `web::limits{.connections = 50}` lets 50 in, over all versions
  together.
- **On [every core](#use-every-core) it works too,** on Linux and Windows. A telephone
  that changes from the Wi-Fi to its mobile network then has to connect again, which its
  browser does by itself after a wait.

## Use every core

One core is enough for most programs. When your handlers compute, or very many people ask,
let all cores serve. That is `net::run_on_every_core` in the place of `net::run`. A ferry
with 40 seats, of which nobody gets the seat of somebody else:

<!-- example: examples/ferry.cpp -->
```cpp
// Sells the seats of a ferry on every core of the computer, each of them once:
//   GET /seats    POST /seats
#include <print>
#include <vtr/net/system_cores.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/serve.hpp>

using namespace vtr;

struct ferry {
  int seats = 40;
  int sold = 0;
};
using shared_ferry = sync::guarded<ferry>; // which one core at a time looks at or changes

struct ticket {
  int seat;
  static constexpr auto json = json::members();
};
struct notice {
  int free;
  static constexpr auto json = json::members();
};

notice free_seats(shared_ferry& boat) {
  return {boat.with([](ferry& it) { return it.seats - it.sold; })};
}
// Looks and takes in one with(): another core may want the last seat at the same moment.
web::result<ticket, web::conflict_t> sell(shared_ferry& boat) {
  const int seat = boat.with([](ferry& it) { return it.sold < it.seats ? ++it.sold : 0; });
  if (seat == 0)
    return web::conflict();
  return ticket{seat};
}
struct ferry_api : web::routes<web::get<"/seats", free_seats>, web::post<"/seats", sell>> {};

int main() try {
  shared_ferry boat;
  net::run_on_every_core([](auto& net, auto& it) { return web::serve<ferry_api>(net, it); }, boat);
  std::println("{} seats sold", boat.with([](ferry& it) { return it.sold; }));
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
```

<!-- output: examples/ferry.out -->
```text
$ ./ferry &
serving on http://127.0.0.1:8080/seats, on ...
$ curl localhost:8080/seats
{"free":40}
$ curl -X POST localhost:8080/seats
{"seat":1}
$ curl -X POST localhost:8080/seats
{"seat":2}
$ seq 100 | xargs -P 20 -n 1 curl -s -X POST localhost:8080/seats | grep -o seat | wc -l
38
$ curl localhost:8080/seats
{"free":0}
$ fg
./ferry
^C
40 seats sold
```

To those who ask it is one server, and to you too: one line says that it serves, one
certificate and one password are good on all cores, and `web::limits` counts everything
together. Whoever connects goes to the core that has the fewest connections, and stays
there.

**Two cores may be in your handlers at the same moment.** So the objects that they get
stand behind the program in the call, and each is one of these:

| You give | The handlers take | What it is for |
| --- | --- | --- |
| a `sync::guarded<ferry>` | `sync::guarded<ferry>&` | what they change: one core at a time is inside `with()` |
| a `const` object | `const prices&` | what nobody changes |
| `net::one_each<shop>(settings)` | `shop&` | one for each core, such as its connection to a database |

What belongs together is done in one `with()`: between two of them somebody else may have
taken the last seat. Forget the `guarded`, or make the object inside the program, where
each core would have a ferry of its own, and the compiler says what to write. With a
`net::one_each` in the call it cannot see the second mistake. Then the server says so when
it starts, on your computer with one core as on the one with 32.

**What came with a request stays with it.** Its bytes lie in memory of the core that
answers it. To keep a name that a client sent for everybody, copy it into a `std::string`
in the `guarded`. A `web::arena` or a stop token in there does not compile. A
`std::string_view` does, and leads to bytes that are gone when the request is.

**Ending it is for all, too.** Ctrl-C ends the server on every core. From your program
`net.core().end_all()` does. [Work beside it](#go-on-with-your-own-work-meanwhile) that
only returns ends the server of its own core, and a line tells you that others may still
serve, and whether the name of `web::found_as` is gone with it.
To serve something else at the same port afterwards, let `net::run_on_every_core` return
and call it again. `net.core().first()` is true on one core alone, for work that is to be
done once.

What the compiler does not see is a global variable that a handler changes, or a pointer
in a `const` object. [net-linux's
guide](../../../hal/linux/net-linux/USAGE.md#use-every-core) has the whole list.

A PC with nothing else on it, not even a system, sells the seats on all its cores too:
[`examples/every-core`](../../../examples/every-core/README.md) is this ferry as an image.
There one core has the network card, and what the others send, a flush too, leaves at that
core's next turn.

## When it goes wrong

Before it serves, `web::serve` throws, with a text for people as you saw above:

- `vtr::state_conflict`: the port is taken (`web::serve_error::port_taken`), or this
  system does not allow it (`port_refused`), which is so for 80 on most Linux systems. A
  line on the console, or to `web::tells`, has said before which port it is. Or this
  machine has not the address in `web::at` (`no_such_address`). Or the file that should
  hold the key holds something else (`web::https_error::key_foreign`), or a file of an
  authority's certificate is missing, has ended, or shows its key to others
  (`no_credentials`, `certificate_ended`, `key_open_to_others`).
- `vtr::invalid_argument`: a limit, a time or a name in `web::called` that makes no sense,
  or a text for `web::at` that is no address and port (`bad_address`); one in the source
  does not compile.
- `vtr::malformed_data`: the kept key is damaged (`key_damaged`). Put a copy back, or
  remove the file. The server never writes over a file that it does not understand. Or the
  files of an authority's certificate are no such pair (`bad_credentials`).
- `vtr::io_failure`: the key's file cannot be read or written, or there are no random
  numbers for a key. Also from `net::run`, on a Linux system that forbids io_uring. The
  password's file fails in the same ways: `web::password_error` has the reasons.
- `vtr::out_of_space`: there is not even memory to begin.

Once it serves, a client that is slow, silent or sends nonsense loses its own connection,
and the server goes on. When a handler throws, its client gets a 500 without the reason,
and you get a line with it: `GET /porch failed: the lamp does not answer`. There is one
such line a second, which counts those that it stands for. `web::tells{...}` takes these
lines in place of the console.

When memory runs out a request gets a 503, or its connection is closed, and nobody waits.
Over https that is not yet so: a machine whose memory is full can end the program, or
leave a connection that never ends. `web::limits` keeps clients from filling it.

**The end.** Ctrl-C, or `kill` on Linux, lets nobody new in, answers the requests that are
open, for up to five seconds, and closes the rest. A second Ctrl-C ends the program at
once. A service on Windows and a board have no Ctrl-C: there your own stop token is the
only way to an orderly end, and without it the process just ends.

## Testing your program

`web::testing::caller` asks your API as a client does, on a network that the test makes
up. No port is used, so tests can run side by side, and your objects are there to look at:

<!-- example: examples/porch_lamp_test.cpp -->
```cpp
// The test of the lamp's API, on a network that the test makes up.
#include "porch.hpp"

#include <print>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/web/testing/caller.hpp>

int main() {
  net::testing::made_up_network net;
  house home;
  auto lamp = web::testing::caller<lamp_api>(net, home);

  const bool turned_on = lamp.put("/porch/on").status == 204 && home.porch;
  const bool says_so = lamp.get("/porch").body == "on\n";
  const bool turned_off = lamp.put("/porch/off").status == 204 && !home.porch;
  const bool no_cellar = lamp.get("/cellar").status == 404;

  std::println("on {}, says so {}, off {}, no cellar {}", turned_on, says_so, turned_off,
               no_cellar);
  return turned_on && says_so && turned_off && no_cellar ? 0 : 1;
}
```

<!-- output: examples/porch_lamp_test.out -->
```text
on true, says so true, off true, no cellar true
```

It takes the options too, `caller<lamp_api>(net, home, web::limits{...})`, but not
`web::https`. With `web::password` it signs in by itself, and `lamp.stranger()` makes the
same calls without the password. `told()` has the lines about handlers that failed. Link
`vtr::network-testing` in the test.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is good for a device, a tool or a service on your own network. It speaks HTTP/1.1, and
HTTP/2 and HTTP/3 when you ask for them. One password for everybody comes with it;
accounts are yours to write, with a filter.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "A certificate is read once" breaks 4: every new one, each 60 days or so, takes a
  restart. Wanted: the server looks at the files again by itself.
- "Without memory for a frame of its sender the program ends," breaks 2: over https a full
  machine can end the server. Wanted: that connection is closed, as over http.
- "News from one core to the event streams of the others." breaks 4: a page that waits for
  news hears those of its own core alone. Wanted: a signal that all cores hear.
