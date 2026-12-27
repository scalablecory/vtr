# 0266: A web server for a device at home

- Status: proposed
- Date: 2026-12-26
- Phase: 12m (the `web-server` item)
- Governs: `libraries/net/web-server/`

## Context

`web::serve` (decision 0261, C and G) puts a lamp on the home network in one short file,
as `lamp.local`, over https if wanted. Its user is somebody who writes a small program for
a device in their own home and is no security expert. With `web::from_everywhere` it is
open to everybody who reaches the port.

At the first trial in a home (2026-12-26) another device opened the lamp by its name and
saw it switched on. Two things went wrong before that: port 8080 was in use by an ordinary
program, and the message did not say which port; and `/` answered 404, since the lamp is
at `/porch`.

The owner's words: "find opportunities for us to add a compositional layer that takes
fine-grained protocol work and exposes it with a refined mondern easy to consume API";
"it's important for each library to understand its user"; of async code, "Where is it
allocating? How large is its coroutine object? Is error handling simple?" (2026-12-26).
All the choices below are Claude's. Nothing of it is built.

## Decision

### The program

```cpp
int main() try {
  house home;
  net::run([&](auto& net) {
    return web::serve<lamp_api>(net, home, web::from_everywhere{}, web::found_as{"lamp"},
                                web::https{.credentials = web::kept_in("lamp.key")},
                                web::password{.kept = web::kept_in("lamp.password")});
  });
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
```

The first start:

```text
the password is k7qm-x3fd-9tzp, with any name. It stays in lamp.password
its certificate is its own, so browsers ask before they trust it: SHA-256 8A:0C:2C:36:...:29:D6:A0:C6
compare the certificate that the browser shows: it begins with 8A:0C:2C:36 and ends with 29:D6:A0:C6
serving on https://127.0.0.1:8080/porch and for other machines
serving on https://lamp.local:8080/porch
```

Later starts say `the password is in lamp.password` in place of the first line, so that a
service does not write it into its log each time.

**What a visitor sees.** They open the address. The browser warns about the certificate;
they compare its beginning and its end with the console and go on. The browser's own
window asks for a name and a password. Then the page is there. How long a browser
remembers each is its own affair: Chromium keeps an accepted certificate for one week,
others were not looked at.

### A password

- **1. `web::password` is asked of everybody, on this computer too.** The task was
  "whoever comes from beyond this computer". A request from a loopback address does not
  prove that: a proxy, a tunnel or an `ssh -L` on the same machine passes strangers on
  from 127.0.0.1, and nothing in the request has to say so. An exception for loopback
  would open the server to them without a word. The price: `curl localhost:8080/porch`
  needs the password too.
- **2. The server makes the password.** Twelve characters from 32 (digits and small
  letters without i, l, o and u, five random bits each), 60 bits from the network's
  entropy source, written `k7qm-x3fd-9tzp`. There is no default, and no way to write one
  in the source. Capitals, hyphens and spaces do not matter when it is typed, and o counts
  as 0, i and l as 1: this loses nothing, since no password has them.
- **3. No password of one's own, for now.** People choose words, and use them elsewhere
  too. A word needs a slow hash (Argon2id), which `crypto` does not have, and a limit on
  guesses over all addresses, with which any stranger can lock the owner out (item 8).
- **4. Where it stays** is told as for the key: `kept_in("lamp.password")`, a line of text
  in a file for the program's user alone; or `kept_in(place)`, a `kept::value` in flash.
  Without `.kept` each start makes a new one, as `web::https{}` does with its key. It uses
  `read_secret`, `write_secret` and `lock_secret` of the network, with the same warning
  when others can read the file. A file with anything else in it ends `serve` before it
  serves, and is not written over. To change the password, remove the file and start
  again.
- **5. It is kept as it is, not hashed.** RFC 7617 section 4 says that servers "ought to
  avoid storing user passwords in plaintext". Its reason is that people reuse their
  passwords; this one belongs to the device and opens nothing else. Its owner can read it
  again in the file. Whoever reads the file could read `lamp.key` beside it as well.
- **6. Compared** with `crypto::equal`, in constant time, as eight bytes: a text that is
  not twelve characters of the alphabet is wrong before that, which says nothing about the
  right one. The server wipes its copy at its end.

**7. Basic (RFC 7617), not a page with a form.**

| | Basic | a login page with a cookie |
|---|---|---|
| looks | the browser's plain window, in its words | ours, and could be beautiful |
| other programs | `curl -u`, every HTTP library | each needs the cookie first |
| the program's own table | untouched | shares its paths with `/login` |
| state on the server | none | sessions, their end, their memory |
| other servers on the host | the browser keeps to the origin, port included | they get the cookie (RFC 6265 8.5) |
| a stranger's website | cannot sign anybody in | needs a defence of its own |
| leaving | close the browser | a button |

Digest (RFC 7616) keeps the password off the wire, but whoever can change plain http can
take the page itself. Basic is the smaller thing that is right. The page is the better
look, and can come later as another option over the same password.

**8. A limit on guesses, for each address:** ten wrong passwords, then one more every ten
seconds. Over it the answer is 429, and the password in the request is not looked at.

- A request without a password is no guess, nor is a text that cannot be one. The same
  wrong password again counts once, so that a page that loads with an old password in six
  requests, or a script that asks each second, does not lock its own computer out.
- Counts for 32 addresses are kept, and the oldest gives way.
- *The rightful user* at another address notices nothing of a stranger's guesses. At the
  same address they are locked out for as long as the stranger goes on: behind one proxy
  or tunnel, or when both use one computer.
- *A stranger with many addresses* gets around the limit. A limit over all addresses would
  stop that, and would be a switch with which anybody at the network turns the owner's
  access off. It is not needed: at 100,000 guesses a second, for a year, the chance to hit
  one of 2^60 passwords is 1 in 365,000. The strength is the protection, and the limit
  keeps the noise down.
- The console says it once a minute at most: `somebody at 192.168.1.23 tries passwords: 10
  were wrong`.

**9. Over plain http** everybody on the way can read the password and use it from then on.
RFC 7617 section 4 says that Basic "SHOULD NOT be used (without enhancements such as
HTTPS)" for what is sensitive. Whether a lamp is, only its programmer knows, so they say
it by name. `web::password` with `web::from_everywhere` and without `web::https` does not
compile:

> web::password: over http others on the network can read the password on its way. Add
> web::https{}, or say web::password_over_http{} if that is good enough here

`web::password_over_http` is the same option otherwise, and its line at each start says
"over http, where others on the network can read it". It keeps out who only tries the
address, which is better than nothing. On a server for this machine alone both compile. A
board has no other programs, so there it counts as for everybody.

**10. What is on the wire.** The check stands before the table, so a stranger learns no
path, and every method and every path gives the same answer.

| The request | The answer | By |
|---|---|---|
| no `Authorization` | 401, `WWW-Authenticate: Basic realm="any name will do", charset="UTF-8"`, and a text that says where the password is found | RFC 9110 11.6.1 and 15.5.2 (MUST have a challenge), 7617 2 (`realm` REQUIRED), 2.1 |
| another scheme, broken base64, no colon, two `Authorization` fields, a wrong password | the same 401 | RFC 9110 11.4 (SHOULD be 401 with a challenge) |
| the right password after any name, or none | the handler's answer | RFC 7617 2 |
| a password that is counted, over the limit, right or wrong | 429, `Retry-After` in seconds, a text | RFC 6585 4, RFC 9110 10.2.3 |
| HEAD | the same status and fields without a body | RFC 9110 9.3.2 |

The scheme's name is compared without case (9110 11.1). The realm is a quoted string, as a
sender MUST write it (11.5). The first colon ends the name, and later ones belong to the
password (7617 2). The console prints no address with the password in it: RFC 9110 4.2.4
deprecates `user:password@`. A 401 is not cached by default, and a 429 MUST NOT be stored:
neither needs a field for that. RFC 7617 2.1 asks a recipient to support all characters of
`OpaqueString`: every one is read, and none but ours is the password.

A website that knows the name `lamp.local` may still send a GET with the browser's stored
password, without seeing the answer, as today: a GET must change nothing. A website that
points its own name here (DNS rebinding) reads nothing any more, since the browser does
not give it the password. That closes a hazard of today's README.

### Trust in the certificate

- **11. One more line at the start** gives the first four and the last four bytes, which a
  person can compare. To make a certificate that agrees in these takes some 2^64 tries,
  about 58 years for one card that makes ten billion a second, and anew for each device.
  The whole fingerprint stays in the line above, as `web::client`'s `exactly` takes it. It
  is compared with the console, or a display of the device's own through `web::tells`: a
  page of the server cannot vouch for the server.
- **12. The certificate also names `lamp-2.local` to `lamp-9.local`**, from the start.
  Then a rename needs no new certificate, and the browser's warning has one reason and not
  two. A name in it takes nothing from another machine, as nobody has signed it: browsers
  trust this one certificate, not its names. With names of the greatest length it grows
  from 583 to 1071 bytes, of 1536; where `web::called` leaves less room, there are fewer
  of them. A certificate kept before this is made anew once. Not solved: two lamps that
  start together can swap names, and then each visitor is warned, rightly. RFC 6762
  section 9 recommends to keep the new name over a restart; `net::machine_name` does not.
  Two devices should be given two names.

### A limit on connections

- **13. `web::from_everywhere` brings 128 connections, 16 of them for one address.**
  `web::limits` says otherwise: `.connections`, and a new `.per_visitor`, each a number or
  `web::no_limit`. Without `from_everywhere`, or on a board that does not say it, nothing
  changes. Over the limit the answer is today's: a 503 over http, a close over https.
  - 16: a browser opens some six connections to a server over HTTP/1.1, so this is two
    browsers on one computer and a script. Eight computers may do that at once.
  - An IPv6 visitor is a whole address, not its /64: at home everybody has the same /64.
  - A loopback address is not counted by visitor: a proxy there stands for many.

  | 128 connections, memory measured with Clang | each | together |
  |---|---|---|
  | http, waiting | 11.7 KiB | 1.5 MiB |
  | https, waiting after a request | 29.6 KiB | 3.7 MiB |
  | http, a body of 64 KiB without its last byte | 96.0 KiB | 12.0 MiB |
  | https, the same | 121.7 KiB | 15.2 MiB |

  These are resident pages on Linux. A board has no pages that are not there yet, and needs
  about 24 MiB in the worst case (estimated from the sizes of the buffers, not measured).
- **14. This disagrees with a sentence of `INTENT.md`:** "If nobody configures a limit,
  there is none." The lead's task asks for the default. Claude's reading: letting
  strangers in is the act that configures it, and the number stands at that option and in
  the guide. If the owner reads it otherwise, `from_everywhere` stays without, and the
  start line says "with no limit on connections: web::limits sets one".

### The first page and the port

- **15. `/` leads to the first page.** When no route takes `GET /`, the server answers it
  with 302 and `Location: /porch`: the first `web::get` of the table that has no
  parameter, no condition and no stream. The lines at the start print that address too. A
  table without such a route keeps the 404. With a password a stranger gets the 401 first.
  A list of all pages was the alternative: it is one more page to design, and it would
  show strangers every address of a server without a password. This shows one.
- **16. A taken port is named, and each half says for whom it is.** A line, then the text
  of the exception, which cannot hold a number (decision 0257 item 18):

  ```text
  port 8080 is in use: by another program, or this one runs already
  the port is taken: end the program that has it. To change this program instead, give it another port in its source: web::port{8081}
  ```
- **17. The server does not take the next free port by itself.** It would save the person
  at the first trial a minute. But the address is what people keep. A bookmark, an icon on
  a phone and the saved password belong to one port, and which program gets 8080 would
  depend on which starts first: one day the bookmark opens the other program. A firewall's
  rule is often for one port. And a second start by mistake, which today ends with this
  message, would run a second server beside the first, with a state of its own over the
  same lamp. Who wants any free port writes `web::port{0}`, which the line then prints.

### What it costs

- **18. Without these options nothing** is linked or stored, which a footprint test holds
  as for https and names. Two exceptions, by choice: item 16's line, and item 15, some 200
  bytes (estimated) in a program that has no `/`; one that has it pays nothing.
- **19. With them**, expected: the password is one block of 1.5 KiB from the default pool,
  taken before it serves, for the password and the 32 addresses. The check is a plain
  function: no coroutine and no allocation for a request. A connection has 32 bytes more
  with `from_everywhere`, for its address and a list. Today `serve`'s frame has 3,664
  bytes with GCC and 3,824 with Clang, and a connection's 224 and 6,168 over http, 368 and
  7,520 over https (GCC takes the rest in further frames). None should grow by over 64
  bytes.
- **20. Errors** are thrown before it serves, as for the key: `malformed_data` or
  `state_conflict` for the file, `io_failure` for no entropy or an unreadable file. Later
  a wrong password is an answer, and never an exception.

### Threats

Held off: somebody who tries the address or guesses; a website that points its name here;
one client that takes all places; a listener on the network, with https, once the
fingerprint was compared.

**Not held off:**

- Whoever goes on without comparing the fingerprint gives the password to whoever answers.
- With `password_over_http` a listener has the password.
- A stranger who uses eight addresses or more takes all 128 places. A silent connection
  keeps its place for 30 s, and then they come again. To let the longest silent one give
  way to a newcomer is a later step.
- Handshakes and requests are not limited in time: a stranger can keep the processor busy.
- There is one password for all. Whoever has it can do everything, and a guest keeps it
  until it is changed.
- Other people on this computer who can read the files, the console or its log.
- Whoever takes the name `lamp.local`. Over https the browser warns; over http it does
  not.
- The internet: a home's router keeps it out, or does not. This is not meant for it.
- Without memory for a frame, https can still end the program (TSM-1).

## Alternatives

- **One word for all**, `web::at_home{"lamp"}`. Shorter, but the visitor meets each part
  (a warning, a password, a name), so the programmer should have chosen it. Worth another
  look when the four words have been tried at home.
- **A program chooses the password**, `web::password{"..."}`. It ends in the source.
- **Three ways of others**, from their documentation on 2026-12-26. code-server makes a
  random password at the first start, keeps it as text in its settings, and allows two
  logins a minute and twelve more an hour. Jupyter makes a token at each start and logs an
  address with it, then sets a cookie. Home Assistant can ban an address after a number of
  failed logins; the ban does not end by itself. Ours is nearest to the first, with a
  limit for each address that ends by itself.

## Consequences

Four words keep a neighbor out of a device at home, within the threats above, and a
password over http has to be said by name. Every browser asks in its own plain window.
What would make us revisit: a trial at home in which people fail at that window or at the
certificate, or a program that needs more than one person's rights.

**To build**, in this order: `kept_in` in a header of its own, so that a password links no
TLS; the password with a fuzz target for `Authorization` and for the file; limits; the
lines, the names in the certificate, the first page. The test's caller signs in by itself,
and `caller.stranger()` does not.

**Open:** a request's body is read whole before `web::serve` sees the request, so a
stranger without the password can make it hold 64 KiB for each connection, within item
13's limit. `http` already asks a handler with streams before it reads the body; whether a
401 can go that way is the first thing to try. Otherwise it is a wish to `http`.

## Evidence

- Memory: a scratch server on loopback at `2f4719de1`, resident memory before and after
  120 and 500 more connections, which agree within 0.1 KiB each. GCC: 6.4 KiB waiting over
  http, 23.2 over https after a request, 91.9 and 116.7 with a body. The machine was
  loaded, which does not change these.
- Frames: `tools/frames/frames.py list` of the same programs. Certificates: 583 bytes with
  one name of 56 characters, 1071 with eight more.
- The program above compiles with GCC and Clang against a stand-in that has the option's
  shape alone; a test program with `caller` and `stranger` lacks only `stranger`. Both are
  target examples on the branch of this record, and not in the tree.
- The RFC sentences were read in the texts of rfc-editor.org. The answers of a browser
  were not tried, nor was any phone. That a browser opens some six connections is general
  knowledge, not a measurement.
- [code-server](https://coder.com/docs/code-server/FAQ),
  [Jupyter](https://jupyter-server.readthedocs.io/en/latest/operators/security.html),
  [Home Assistant](https://www.home-assistant.io/integrations/http/), and Chromium's
  `stateful_ssl_host_state_delegate.cc` for the week.
