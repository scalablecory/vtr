# 0266: A web server for a device at home

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-26)
- Date: 2026-12-26
- Phase: 12m (the `web-server` item)
- Governs: `libraries/net/web-server/`

## Context

`web::serve` (decision 0261, C and G) puts a lamp on the home network in one short file,
as `lamp.local`, over https if wanted. Its user is somebody who writes a small program for
a device in their own home and is no security expert. With `web::from_everywhere` it is
open to everybody who reaches the port.

At the first trial in a home (2026-12-26) another device opened the lamp by its name and
saw it switched on. Before that the program did not start: port 8080 was in use by an
ordinary program, and the message did not say which port. That `/` answers 404, since the
lamp is at `/porch`, was seen by the worker who wrote the text of the trial, not by the
person who made it.

The owner's words: "find opportunities for us to add a compositional layer that takes
fine-grained protocol work and exposes it with a refined mondern easy to consume API";
"it's important for each library to understand its user" (both 2026-12-26); of async code,
"Where is it allocating? How large is its coroutine object? Is error handling simple?"; of
limits, "If nobody configures a limit, the expectation is the app will crash from OOMing"
(both 2026-12-22, `plan/adhoc/anti-monkeys-paw.md`).

**The owner has not asked for a password by name.** It comes from an agent's list in phase
12m of what the author of such a program would miss first, and is Claude's proposal. So it
is an option that a program turns on, and no default. It was tried in a Windows 11 machine
in QEMU, with Edge (2026-12-26, under Evidence). No phone has opened it yet.

All the choices below are Claude's.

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
its certificate is its own, so browsers ask before they trust it: SHA-256 8A:0C:2C:36:...:29:D6:A0:C6
in the browser's details of the certificate it begins with 8a0c2c36 and ends with 29d6a0c6
the password is k7qm-x3fd-9tzp. It stays in lamp.password
serving on https://127.0.0.1:8080/porch and for other machines
serving on https://lamp.local:8080/porch
```

Later starts say `the password is in lamp.password` in place of the third line, so that a
service does not write it into its log each time.

**What a visitor sees.** They open the address. The browser warns about the certificate;
they compare its beginning and its end with the console and go on. A small page says
`lamp.local asks for its password` and where that is found. They type it, the browser
offers to keep it, and the page that they wanted is there. That browser is not asked again
for 400 days, also when it or the lamp starts anew. How long a browser keeps a certificate
that was accepted is its own affair: Chromium says one week, others were not looked at.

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
  guesses, with which any stranger can lock the owner out (item 8).
- **4. Where it stays** is told as for the key: `kept_in("lamp.password")`, a line of text
  in a file for the program's user alone; or `kept_in(place)`, a `kept::value` in flash.
  Without `.kept` each start makes a new one, as `web::https{}` does with its key. It uses
  `read_secret`, `write_secret` and `lock_secret` of the network, with the same warning
  when others can read the file. A file with anything else in it ends `serve` before it
  serves, and is not written over. To change the password, remove the file and start
  again: that also asks every browser anew. A place has no file that a person could open,
  so with one the line shows the password at each start, as it does without `.kept`.
- **5. It is kept as it is, not hashed.** RFC 7617 section 4 says that servers "ought to
  avoid storing user passwords in plaintext". Its reason is that people reuse their
  passwords; this one belongs to the device and opens nothing else. Its owner can read it
  again in the file. Whoever reads the file could read `lamp.key` beside it as well.
- **6. Compared** with `crypto::equal`, in constant time, as twelve characters: a text
  that is not twelve characters of the alphabet is wrong before that, which says nothing
  about the right one. The server wipes its copy at its end.

**7. A page of the server's own asks for it**, and not the browser's window (Basic, RFC
7617). Both were tried in Edge:

| | the browser's window | the page |
|---|---|---|
| says what the password is for | no: it asks for a username and a password, and does not show the realm | `lamp.local asks for its password`, and where it is found |
| a wrong one | the same empty window, without a word | "That is not the password." |
| an empty one | the same | "Please fill out this field", the browser's own |
| the browser keeps it | no offer, with a name or without | offers "Save your password?" |
| after a restart of the browser | asks again | does not ask |
| other programs | `curl -u` | the same: see below |

- **The program never sees the page's form.** The page stands at whatever address was
  opened, and the right password leads back there. Its form goes to an address of the
  server's own, `/?vtr-password-form-8d2f41c6`, with the opened one in a field `to`. If it
  went to the opened address, a second tab's form, which the browser sends with the cookie
  of the first, would reach the program with the password in it. A POST to that address is
  the server's by its method and target alone, with a cookie or without. No program has
  such a query by accident; one that chooses it gets the server's page there. Who has
  signed in already is led on, whatever the form says.
- **The server keeps no sessions.** The cookie holds HMAC-SHA-256 with the password as the
  key over a fixed text and the scheme, so that what was recorded over http is not good
  over https. It is the same for every browser and after a restart. That
  matters: Edge neither fills in nor offers a saved password on a page whose certificate
  it does not trust, so a cookie that ends with the server would have people type the
  twelve characters again each time. The price is that one browser cannot be signed out
  from here, only all of them, by another password.
- **The cookie** is called `__Host-vtr-8080`, by the port, since a browser sends one to
  every port of a host (RFC 6265 8.5). It is `Secure`, `HttpOnly` and `SameSite=Lax`:
  pages of other websites do not send it, but for a link that somebody follows. With
  `Strict` that link would ask for the password again. It lasts for 400 days, which is as
  long as browsers keep one. Over http it is `vtr-8080` without `Secure`, since a browser
  takes neither the prefix nor the word there.
- **Other programs** send the password with each request, as `Authorization: Basic` with
  any name: `curl -u :PASSWORD`. The server takes it and never asks for it. That is why
  the answer is a 403 and not a 401: a 401 must carry a challenge (RFC 9110 15.5.2), and
  the challenge opens the browser's window, also for a page's own `fetch`. A program that
  waits for a challenge before it sends the password has to be told not to, as `wget` with
  `--auth-no-challenge`.

Digest (RFC 7616) would keep the password off the wire, but whoever can change plain http
can take the page itself.

**8. There is no limit on guesses, on purpose.** The strength of the password is the
protection: at 100,000 guesses a second, for a year, the chance to hit one of 2^60 is 1 in
365,000. A limit would add nothing to that, and would cost the rightful user something:

- *One for each address* locks out whoever shares it with the stranger, behind one proxy
  or tunnel or at one computer, and a stranger with many addresses gets around it. It
  needs a table, and an answer 429 that programs must understand.
- *One over all addresses* is a switch with which anybody at the network turns the owner's
  access off.

Whoever wants to add one needs a reason that is not here: above all passwords that people
choose themselves (item 3). The console says once a minute at most that somebody tries:
`a wrong password came from 192.168.1.23`, with `(and 40 more before)` where it kept
quiet. A request without a password is no try, nor is an old cookie: a browser sends that
by itself after the password was changed. Whoever guesses cookies guesses passwords, with
the same chance and without a line. Whoever has a cookie is in already, and can also try
passwords on it without the server: at ten billion a second, which item 11 allows one
card, all 2^60 take 3.7 years. What no line has told is told at the server's end.

**9. Over plain http** everybody on the way can read the password, and the cookie, and use
them from then on. Whether that matters for a lamp only its programmer knows, so they say
it by name. `web::password` with `web::from_everywhere` and without `web::https` does not
compile:

> web::password: over http others on the network can read the password on its way. Add
> web::https{}, or say web::password_over_http{} if that is good enough here

`web::password_over_http` is the same option otherwise, and its line at each start says
"it goes over http, where others on the network can read it". It keeps out who only tries
the address, which is better than nothing. On a server for this machine alone both
compile. A board has no other programs, so there it counts as for everybody.

**10. What is on the wire.** The check stands before the table, so a stranger learns no
path: every method and every path gives the same answer. Only what the server refuses
anyway goes first (421 for another name, 403 for another website's page, 503 over a
limit), and what `http` refuses by itself.

| The request | The answer | By |
|---|---|---|
| no password, `Accept` with `text/html` | 403 and the page | RFC 9110 15.5.4 |
| no password, else | 403 and a text that says how to send it | 15.5.4 |
| `Authorization` with another scheme, which may be the program's own | as without a password | 15.5.4 |
| `Authorization: Basic` with broken base64, no colon or a wrong password; two such fields | the same 403, and the text says that it is wrong | 15.5.4 ("the server considers them insufficient") |
| the right password after any name, or none | the handler's answer | RFC 7617 2 |
| a right cookie | the handler's answer | RFC 6265 |
| the page's form with a wrong `password` | 403 and the page with "That is not the password." | 15.5.4 |
| the page's form with the right one | 303 to the address that was opened, and the cookie | RFC 9110 15.4.4 |
| the page's form from who has signed in | 303 to that address | 15.4.4 |
| HEAD | the same status and fields without a body | 9.3.2 |

The page's form is the POST to its own address and nothing else: a program's form may have
a field `password`, which is no try. A form longer than 1024 bytes is not the page's, and
is thrown away. Where a POST meets the page, as a form of the program's does once the
cookie is gone, the right password leads to `/`: the address behind it may not be one that
can be opened. The 303 names the opened address only if it is a path on this server of at
most 150 characters, for `//evil.example` would be another one, and else `/`; the page
then says that the first page comes, and not the address that was opened. The 150 are what
is left beside the cookie in the 512 bytes that `http` has for the head of an answer from
a stream: a longer head is a 500, without the cookie. The page writes the address as text,
so that no address adds anything to the page.

**A stranger takes no place** of `web::limits{.requests = ...}`: as many half forms as
there are places would shut the owner out. The server's end waits for no form that is
still on its way.

**Behind a password** a page of the program without a `Cache-Control` gets `private,
no-cache`, so that no cache on the way keeps it for others, and a browser asks again after
the password was changed. A page that has one keeps it.

The scheme's name is compared without case (9110 11.1). The first colon ends the name, and
later ones belong to the password (7617 2). RFC 7617 2.1 asks a recipient to support all
characters of `OpaqueString`: every one is read, and none but ours is the password. The
console prints no address with the password in it: RFC 9110 4.2.4 deprecates
`user:password@`. Each of these answers has `Cache-Control: no-store`, since a 403 could
be kept otherwise, and the page allows itself no script and no frame around it
(`Content-Security-Policy`).

A website that knows the name `lamp.local` may still lead somebody here by a link, whose
GET has the cookie: a GET must change nothing. A website that points its own name here
(DNS rebinding) reads nothing any more, since the browser does not give it the cookie.
That closes a hazard of today's README.

### Trust in the certificate

- **11. One more line at the start** gives the first four and the last four bytes, which a
  person can compare. It writes them as Edge does, in small letters without colons. (Edge
  shows two such numbers, and the one of the certificate is the first.) The line comes
  with `web::https`, whether or not there is a password. To make a certificate that agrees
  in these takes some 2^64 tries, about 58 years for one card that makes ten billion a
  second, and anew for each device. The whole fingerprint stays in the line above, as
  `web::client`'s `exactly` takes it. It is compared with the console, or a display of the
  device's own through `web::tells`: a page of the server cannot vouch for the server.
- **12. The certificate also names `lamp-2.local` to `lamp-9.local`**, from the start.
  Then a rename needs no new certificate, and the browser's warning has one reason and not
  two. A name in it takes nothing from another machine, as nobody has signed it: browsers
  trust this one certificate, not its names. With names of the greatest length it grows
  from 583 to 1071 bytes, of 1536. Where `web::called` leaves less room the server does
  not start, with the text for names that are too long together: a certificate that lacks
  some of the names would be a surprise on a later day. From `lamp-10.local` on browsers
  warn, and the line says so. A certificate kept before this is made anew once, with its
  key. Not solved: two lamps that
  start together can swap names, and then each visitor is warned, rightly. RFC 6762
  section 9 recommends to keep the new name over a restart; `net::machine_name` does not.
  Two devices should be given two names.

### Connections

- **13. No limit comes by itself.** The owner's words above decide it: a limit is what the
  program configures, `web::limits{.connections = ...}`, and `web::from_everywhere` brings
  none and no line about it. The guide says beside that option what a connection costs, so
  that a number can be chosen. Resident pages on Linux, with Clang:

  | One connection | http | https |
  |---|---|---|
  | waiting | 11.7 KiB | 29.5 KiB after a request |
  | a body of 64 KiB without its last byte | 96.0 KiB | 121.7 KiB |

  A board has no pages that are not there yet, and needs up to 190 KiB for each (estimated
  from the sizes of the buffers, not measured). A limit for each visitor is not planned:
  it is a wish until a program needs it. The better later step is that the longest silent
  connection gives way to a newcomer.
- **14.** Withdrawn: it weighed a limit by default against `INTENT.md`.

### The first page and the port

- **15. `/` leads to the first page.** When no route takes GET or HEAD for `/`, the server
  answers it with 302 and `Location: /porch`: the first `web::get` of the table that has
  no parameter, no condition and no stream. The lines at the start print that address too,
  unless it has over 40 characters. A table without such a route keeps the 404. With a
  password a stranger gets the 403 first.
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
  as for https and names. Two exceptions, by choice: item 16's line, and item 15 in a
  program that has no `/`; one that has it pays nothing for that. In `porch_lamp` with
  Clang both together are 1.3 KB: 960 bytes of `.text`, 320 of `.rodata` and 24 of
  `.data`, of which the way to the first page is about 610. Over https without a name it
  is 1,008, 336 and 24.
- **19. With them:** the check is a plain function, without an allocation for a request.
  The page takes a coroutine frame for the request that gets it (see "Before the body"):
  1,664 bytes with GCC, 5,344 with Clang. The frames of `porch_lamp_home`, which has a
  name too, beside those of `porch_lamp_https`:

  | Frame | GCC, https | GCC, home | Clang, https | Clang, home |
  |---|---|---|---|---|
  | `serve` | 3,432 | 6,848 | 3,984 | 7,712 |
  | a connection's largest | 536 | 1,176 | 7,520 | 13,448 |

  This was expected to grow by 64 bytes at the most, and with Clang a connection grows by
  5.8 KiB, also for who has signed in. None of it is the page's or the check's: the page's
  frame is taken from the pool while a stranger is answered (`gnu::noinline` keeps it out of
  the connection's, which has 18,784 bytes without it), and the guard hands on the
  program's own task. It is `http`'s. A server whose handler may stream has
  `connection::stream_request`, 4,672 bytes, which Clang puts into the connection's frame
  beside that of the plain way; and such a handler has to be awaited, 1,072 bytes more, also
  where the program's functions are plain. In a copy of `http` with `gnu::noinline` at
  `stream_request` a connection has 8,784 bytes, and 7,712 when `mixed` in its `server.hpp`
  also takes a handler that is not awaited: 192 more than without a password, and the
  program is 6 KiB smaller. By the code a table with a stream of its own pays for both
  without a password too; that was not measured.
  What pages a waiting connection then has was not measured. The program's code and
  constants are 821,454 bytes with GCC and 647,501 with Clang (`size`), of which some 48
  KiB with Clang are the password's: that much more than https and the name add to
  `porch_lamp`, each alone.
- **20. Errors** are thrown before it serves, as for the key: `malformed_data` for a file
  that holds no password of the server's, `io_failure` for no entropy or an unreadable
  file. Later a wrong password is an answer, and never an exception.

### Threats

Held off: somebody who tries the address or guesses; a website that points its name here;
a listener on the network, with https, once the fingerprint was compared.

**Not held off:**

- Whoever goes on without comparing the fingerprint gives the password to whoever answers.
- With `password_over_http` a listener has the password.
- One client can take all places, or all memory where no limit is configured. A silent
  connection keeps its place for 30 s, and then they come again.
- Handshakes and requests are not limited in time: a stranger can keep the processor busy.
- There is one password for all, and one cookie. Whoever has either can do everything, and
  a guest keeps it until the password is changed.
- Whoever has an address after the server. A browser that opened the server by its address
  sends the cookie to the next machine there, for up to 400 days. Over https a warning
  comes first. The guide says to open it by its name.
- Another program on the same computer that serves a website too: a browser that opens it
  under the same name sends it the cookie, whatever the port. Over http that is above all
  `localhost`, where any program may listen, and a link on any website can send the
  browser there. Over https such a program needs a certificate that the visitor trusts.
- What was recorded before a change to https. The cookie is another one then, but the
  password is the same: the guide says to remove its file once.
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
  failed logins; the ban does not end by itself. Ours is nearest to the first, without its
  limit (item 8).

## Consequences

Four words keep a neighbor out of a device at home, within the threats above, and a
password over http has to be said by name. What would make us revisit: a trial at home, or
on a phone, in which people fail at the page or at the certificate; or a program that
needs more than one person's rights, or a page in its own colors or language.

`kept_in` has a header of its own, so that a password links no TLS. The test's caller
signs in by itself, and `caller.stranger()` does not.

**Before the body.** A body is read whole before a handler of the table sees the request,
so a check there would let a stranger without the password make the server hold 64 KiB on
any number of connections, with no limit configured. So the refusal comes before that,
with `http` as it is: its handlers that pick their kind for each request
(`http::mixed_handler`) are asked with the head alone, and the server's own handler claims
every request without the right password and answers it on the streaming path, for a table
of plain functions and for one with a coroutine and a stream:

- The refusal comes after the head, before any of the body.
- `http` then reads the body in its receive buffer of 16 KiB and throws it away. The
  connection stays, and the next request with a password is answered.
- A body that never comes ends the connection after `web::times::body`, 30 s, as today,
  with 16 KiB held and not 80.
- With `Expect: 100-continue` the refusal comes, and the connection closes. A body over
  the limit is a 413 before anybody is asked for a password, which tells a stranger
  nothing but that.
- For that path every request goes through a handler that is awaited, also in a table of
  plain functions; it is ready at once, without a frame of its own. Item 19 has the
  memory; the time was not measured. A program without a password keeps the path that it
  has.

## Evidence

- Memory: a scratch server on loopback at `2f4719de1`, resident memory before and after
  120 and 500 more connections, which agree within 0.1 KiB each. GCC: 6.4 KiB waiting over
  http, 23.2 over https after a request, 91.9 and 116.7 with a body. The machine was
  loaded, which does not change these.
- Frames: `tools/frames/frames.py list` of the same programs. Certificates: 583 bytes with
  one name of 56 characters, 1071 with eight more.
- The program above is `examples/porch_lamp_home.cpp`, which `porch_lamp_home_runs` asks
  with curl.
- Items 1 to 10 and "Before the body": `web_server_password_test` and
  `web_server_sign_in_test`, on the made-up network, with the fuzz target
  `web_server_sign_in_fuzz`; over https a case of `web_server_https_test`. Items 11, 12
  and 15 to 17: `web_server_front_page_test`, `web_server_test`, `web_server_https_test`
  and `web_server_name_test`. The bytes of item 18 are `footprint.py diff` against
  `db8ed3b77`.
- A fresh reader of the first version (`1d5673116`) found no way past the password. They
  found that half forms took the owner's places, and that a second tab's form reached the
  program; and the three threats of an address, of `localhost` and of what was recorded.
- **The trial of the password** (2026-12-26): a throwaway copy of the server that had both
  the browser's window and a page, as a Windows program in a machine of QEMU (Windows 11
  24H2, build 26100, and its Edge), on a network without another member. What item 7's
  table says was seen there, each with a wrong, an empty and the right password, before
  and after a restart of the browser and of the server. The cookie of that copy was a new
  one at each start, which showed why it must not be. Also seen:
  - Edge opens `https://lamp.local:8437/` and says `ERR_CERT_AUTHORITY_INVALID`; two
    clicks lead to the whole SHA-256; "Advanced" and "Continue to lamp.local (unsafe)" go
    on, which it remembers over a restart. As `lamp-2.local`, beside a second lamp, it
    warns for the same reason and not of the name.
  - Windows' firewall asks at the first start with `web::from_everywhere`. "Allow" is
    right on a private and on a public network: it ticks the kind that the computer is on.
    "Cancel" leaves two rules that block, and Windows never asks again for that file,
    while the program and the computer's own browser notice nothing.
  - Not tried: a phone, another browser, and whether another machine gets in, of which
    only the firewall's rules were read.
- **The same machine and Edge with `porch_lamp_home` itself** (2026-12-26). Two tabs asked
  for the password, one at an address of 150 characters and one at 151, whose page said
  that it leads to the first page. After the sign-in in one tab the page in the other,
  sent all the same, went on too, and "Back" showed the lamp and not the form. With
  another password after a restart the page asked anew, the old one was told to be wrong,
  and one sign-in was good for both tabs. Edge offered to save the password, but did not
  fill it in again: the field stayed empty, also after a click into it. After "Cancel" in
  the firewall's window, a tick at "Allow an app through Windows Firewall" turned both
  rules from block to allow.
- The RFC sentences were read in the texts of rfc-editor.org. That a browser opens some
  six connections is general knowledge, not a measurement.
- [code-server](https://coder.com/docs/code-server/FAQ),
  [Jupyter](https://jupyter-server.readthedocs.io/en/latest/operators/security.html),
  [Home Assistant](https://www.home-assistant.io/integrations/http/), and Chromium's
  `stateful_ssl_host_state_delegate.cc` for the week.
