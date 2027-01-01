# web-server

Status: experimental (0.1.0). Decision 0261 (C).

Names: target `vtr::web-server`, include `<vtr/web/...>`, namespace `vtr::web`.

A web server in your own program: a page or an API beside what else it does. One call
serves a table of `web`'s routes with the program's own objects, on this machine alone
until told otherwise, and ends with Ctrl-C after the last answer. It runs on Linux and
Windows, on a network that a test makes up, and compiles for boards.

[USAGE.md](USAGE.md) shows it in use.

- Port 8080, or `web::port`; for other machines with `web::from_everywhere`; or one
  address and port with `web::at`.
- Who types the address alone sees the first page of the table.
- An orderly end, by Ctrl-C, `kill` or the program's token: nobody new, then the requests
  that are open, then the program.
- Limits at run time: connections, requests, the sizes of a request, and every wait.
- A line for the person at the console: where it serves, which handler failed and why.
- The refusals of the server and of the program in one form, with an object that has
  `answer_refusal` ([`web`](../web/README.md)).
- A test calls the API in one line, without a port of the system.
- Another website cannot use a server that is for this machine alone (DNS rebinding).
- https with one option, `web::https`: a certificate that the server makes for itself,
  kept in a file or in flash, so that a browser is asked to trust it once. It uses the
  processor's instructions for AES where the network names them (`crypto_features`), and
  says when it starts that it is slow where the network does not.
- The same option with a certificate that an authority signed, for strangers:
  `web::from_files` takes the two files that certbot writes, `web::from_pem` their texts.
  What browsers would refuse does not start, and a line says which file it is and what
  helps.
- A password with one option, `web::password`: the server makes it, and its own page asks
  each browser for it once. No handler sees a request without it.
- A name at home with one option, `web::found_as{"lamp"}`: others open
  `http://lamp.local:8080` and find the server in lists of web servers.
- Every core of the computer, on Linux and Windows, when the program runs by
  `net::run_on_every_core`: one server to its clients and in its lines, at one port of TCP
  and one of UDP.
- HTTP/2 beside HTTP/1.1 at the same port with one option, `web::h2`: over https a
  browser sends all its requests at once over one connection. Without https, clients that
  begin with HTTP/2, such as proxies, get it too.
- HTTP/3 beside them with one option more, `web::h3`: the server's answers over TCP tell
  clients of it, and a lost packet then holds up one answer and not all. Long answers go
  in datagrams of 1,444 bytes where the path to the client takes them, or with
  `web::h3_in_small_datagrams` always in such of 1,200 at most.

API: `vtr/web/serve.hpp` (`serve`), `vtr/web/serve_options.hpp` (`port`,
`from_everywhere`, `at`, `called`, `limits`, `times`, `tells`, `arenas_from`),
`vtr/web/serve_error.hpp` (`serve_error`), `vtr/web/cores_error.hpp` (`cores_error`);
`vtr/web/kept_in.hpp` (`kept_in`); `vtr/web/https.hpp` (`https`), `vtr/web/from_files.hpp`
(`from_files`, `from_pem`), `vtr/web/kept_identity.hpp` (`kept_identity`),
`vtr/web/https_error.hpp` (`https_error`); `vtr/web/h2.hpp` (`h2`);
`vtr/web/h3.hpp` (`h3`, `h3_in_small_datagrams`); `vtr/web/password.hpp` (`password`,
`password_over_http`), `vtr/web/kept_password.hpp` (`kept_password`),
`vtr/web/password_error.hpp` (`password_error`); `vtr/web/found_as.hpp` (`found_as`); for
tests `vtr/web/testing/caller.hpp` (`web::testing::caller`), over
[`network-testing`](../network-testing/README.md)'s network.

Examples: `examples/porch_lamp.cpp` (a lamp with three routes),
`examples/porch_lamp_name.cpp` (the same as `lamp.local`),
`examples/porch_lamp_https.cpp` (for other machines, over https),
`examples/porch_lamp_signed.cpp` (for strangers, with an authority's certificate),
`examples/porch_lamp_home.cpp` (with a name, https and a password),
`examples/box_office.cpp` (an API that says no in a form of its own),
`examples/bills.cpp` (customers who are told apart by a filter),
`examples/kettle.cpp` (a server beside the program's own work),
`examples/greenhouse.cpp` (a page that asks for forty things at once, over HTTP/2),
`examples/next_bus.cpp` (for telephones on a network that loses packets, over HTTP/3),
`examples/ferry.cpp` (a server on every core),
`examples/porch_lamp_test.cpp` (testing such a program).

Untrusted input: the file with the server's key, fuzzed by `web_server_kept_file_fuzz`; the form, the cookie and the field with a password, and its file, fuzzed by `web_server_sign_in_fuzz` (requests are parsed by `http`, targets by `uri`, TLS by `tls`, each fuzzed there)
Footprint gate: `web-server_footprint`, `web_server_plain_footprint`, `web_server_nameless_footprint`, `web_server_open_footprint`, `web_server_home_footprint`, `web_server_password_footprint`, `web_server_own_footprint`, `web_server_given_footprint`

## Files

- `include/vtr/web/serve.hpp`: the call, and what it promises.
- `include/vtr/web/serve_options.hpp`: what it can be told.
- `include/vtr/web/serve_error.hpp`: why it does not start.
- `include/vtr/web/cores_error.hpp`: why it does not start on several cores.
- `include/vtr/web/detail/many_cores.hpp`, `src/many_cores.cpp`: what the servers of all
  cores count together, tell once and make once.
- `include/vtr/web/detail/server_parts.hpp`: what stands in the place of an option that
  the program did not give.
- `include/vtr/web/https.hpp`: the option for https, and one connection's TLS.
- `include/vtr/web/h2.hpp`: the option for HTTP/2.
- `include/vtr/web/h3.hpp`: the option for HTTP/3.
- `include/vtr/web/detail/over_quic.hpp`, `src/over_quic.cpp`: its UDP port, the handlers
  of each request there, the field that tells of it.
- `include/vtr/web/detail/quic_places.hpp`, `src/quic_places.cpp`: the places of its
  connections, who gets one, and who gives way at the limit.
- `include/vtr/web/detail/many_requests.hpp`: a connection of HTTP/2: the handlers of each
  request, and its settings.
- `include/vtr/web/detail/first_bytes.hpp`: without https, which version a connection
  begins with.
- `include/vtr/web/from_files.hpp`: a certificate that an authority signed, as files or as
  texts.
- `include/vtr/web/detail/given_identity.hpp`, `src/given_identity.cpp`: reads such a
  pair, and says what is wrong with it.
- `include/vtr/web/https_error.hpp`: why there is no https.
- `include/vtr/web/kept_identity.hpp`: the server's key and certificate as they are kept,
  and the format of the file.
- `include/vtr/web/detail/own_identity.hpp`, `src/own_identity.cpp`: makes the key and the
  certificate, and looks at a kept one.
- `include/vtr/web/kept_in.hpp`: where an option keeps its secret.
- `include/vtr/web/password.hpp`: the options for a password.
- `include/vtr/web/password_error.hpp`: why there is no password.
- `include/vtr/web/kept_password.hpp`: the password as a place of `kept::value` has it.
- `include/vtr/web/detail/own_password.hpp`, `src/own_password.cpp`: makes the password,
  reads a kept one, and compares it with what somebody types.
- `include/vtr/web/detail/sign_in.hpp`, `src/sign_in.cpp`: who knows the password, the
  cookie, and the page that asks for it.
- `include/vtr/web/detail/guarded.hpp`, `src/guarded.cpp`: the handler that stands before
  the program's, and what caches are told of its pages.
- `include/vtr/web/detail/kept_file.hpp`, `src/kept_file.cpp`: a file with a secret, which
  servers that start at once agree on.
- `include/vtr/web/detail/wiped.hpp`: a value that is wiped when it goes.
- `include/vtr/web/found_as.hpp`, `src/found_as.cpp`: the option for a name under
  `.local`, that name while the server runs, and its lines.
- `include/vtr/web/testing/caller.hpp`: calls an API in a test.
- `include/vtr/web/detail/server.hpp`: the listener, the connections, the end.
- `include/vtr/web/detail/watched.hpp`: the program's handler as the server calls it: what
  it throws, and how many run.
- `include/vtr/web/detail/front_page.hpp`: a table's first page, and the route that leads
  there from `/`.
- `include/vtr/web/detail/serving.hpp`, `src/serving.cpp`: what a server knows of its
  connections, whom it refuses, its lines.
- `include/vtr/web/detail/called.hpp`, `src/called.cpp`: what `web::called` takes, and
  which hosts it means.
- `include/vtr/web/detail/own_text.hpp`, `src/own_text.cpp`: a text that an option keeps.

## Ownership, cancellation, allocation

The network and the state objects outlive the call, and so do the memory in
`web::arenas_from` and a place in `web::kept_in`. All else is copied: a text in
`web::called` or `web::kept_in` takes a block of the default pool each, which `serve`
keeps to its end, and may be gone before it starts. `serve` returns when its last
connection has ended, so nothing of it is left then.

The token, or Ctrl-C, ends it in this order: the listener; connections without a request;
connections with one, after their answer; after `times::last_answers` (5 s) everything
that is left, whose handlers' tokens then say so. Only a handler that waits without its
token can hold the end up longer, and the server says that it waits.

Each connection has a frame, and a receive buffer of `limits::receive_bytes`, from the
default pool and pages; a request takes a response buffer of 4 KiB and an arena, and gives
them back. A body lies in memory whole before its handler, or a route that takes none,
sees it: 99.6 KiB for one of 64 KiB whose last byte does not come, for `times::body`. An
answer that nobody reads is held whole for `times::sending`, which begins again with each
piece that is taken. When there is no memory a request gets 503 at once, or its connection
is closed; a 500, when it was the handler that got none.

With `web::h2` a connection that speaks HTTP/2 holds about 110 KiB, most of it 100 places
for requests, and each request 8 KiB, its body and its handler's frame. A request that its
client takes back keeps its place until its handler has ended. `times::head` holds for
each head and for the client's first settings, and ends the whole connection: nothing
behind a head that is not whole can be read.

With `web::h3` each connection has a place of some 110 KiB, taken when clients come, eight
at a time (by the sizes of its parts). While its handshake lasts it takes 165 KiB
(measured as resident memory of 1,000 at once, Linux; 168 KiB of 5,000), and what holds
secrets is wiped at the end of that. Of the free places 32 stay, and a quarter of those in
use; the others go back when further clients come, four with each, so a server to which
nobody comes any more keeps them. A client for whom there is no memory is refused at once,
and comes over TCP; at the end a line says so. `limits` count the connections and requests
of all versions together, but no connection in its closing period, unless there are more
of those than the limit. Who has not proven that it receives at its address (a round trip)
gives its place to a client over TCP when the limit is reached, and is told so. With 256
such connections at once, in their handshakes or closed again, each new client proves its
address first, which costs it a round trip, so datagrams with forged addresses take the
memory of 256 handshakes at most, some 42 MiB. The end is the same as over TCP: who has no
request is told to go, and one that is running has `times::last_answers`.

A connection of HTTP/1.1 gives its receive buffer back when nobody has asked anything for
`times::quiet`, a second, and takes one when something comes (memory: decision 0295).
Where strangers come, `limits::connections` bounds what all of them can take together.

With `web::https` each connection has 72 KiB of pages more, for its keys and records,
wiped when it ends; after `times::quiet` 64 of them go back, wiped, until something comes.
One of HTTP/2 keeps them. Without memory
for a frame of its sender the program ends, or that connection never does: `partial`, a
defect of `tls-stream` (TSM-1 in `plan/reviews/2026-12-26-tls-stream-out-of-memory.md`).

With `web::from_files` both files are read into 64 KiB of pages, which are wiped and given
back before the server serves; the certificates (12 KiB) and the key lie in `serve`'s
frame. The texts of `web::from_pem` are the caller's, and stay until it serves.

The server's own key is wiped when `serve` ends, and so are the copies that it makes. What
a place of `kept::value` copies in its own frames is not. With `web::password` the
password and the cookie lie in `serve`'s frame, and are wiped at its end as well. Copies
that nobody wipes stay in what other parts hold: a connection's receive buffer and the
head in its arena, the answer with `Set-Cookie`, the console's buffer with the line that
shows it.

A stranger to a server with `web::password` takes no place of `limits::requests`, and no
memory for a body: it is read in the receive buffer and thrown away. The answer takes a
frame of its own from the default pool for as long as it is being given.

### On every core

Under `net::run_on_every_core` each core calls `serve` with the same options, and each has
the connections that it was given, with their buffers, from first to last. `web::limits`
is that of all cores together, for connections and for requests. The first core makes or
reads the key and the password, or finds that it cannot, and the others wait for it; one
of them has the name of `web::found_as`. A line is told once for all: where they serve,
with the number of cores; failed handlers, one a second; what is open at the end, summed.
A core that is not ready after one second is not waited for, and the line says so. Ctrl-C
and `net.core().end_all()` end it on all cores. A `serve` that is stopped otherwise ends
on its own core alone; the others go on, and a line says so once. The name of
`web::found_as` goes with the core that has it, and the line says that too. A connection
that this core had just been given may be closed without an answer.

Over HTTP/3 the system gives each client to one core, by a hash of the addresses and ports
of both ends. That is even for many clients, and not for a few: of eight, one core may get
five. A new client can wait behind a core that computes while another one sleeps, which
over TCP it does not. The cores wait for each other, for a second at most, before the
first one answers over UDP, since the hash divides anew when a core opens its socket. At
the end each keeps its socket until the last one is done. `limits::connections` is one
number for all cores and versions. Who takes the last place at the same moment as another,
on another core, is refused after its handshake, and no request of it reaches a handler.
The 256 handshakes without a proven address are each core's own, so forged datagrams take
the memory of 256 on each core: 42 MiB with one, 336 MiB with eight (calculated from the
165 KiB that one handshake was measured to take). When the cores together reach the limit
while forged ones have places at a core, as many of those as it takes give way to the next
client there, or none when that would not be enough.

The program's objects are the cores' together, and handlers and filters run on several at
once. So each is const, or made for threads (`sync::guarded`), or there is one for each
core (`net::one_each`). One that the program makes itself on each core would show each
client the core's own, and a global one is in no guard that the server knows of: neither
compiles, and where a `net::one_each` is beside it, or the type is made for threads, it is
refused at the start with a line that names its type, also on a machine with one core. A
request's arena, body or stop token in a `sync::guarded` does not compile either: its own
core uses what is behind it without the guard.

### Errors

`serve` throws before it serves: `state_conflict` for a port that is taken or not allowed,
whose number a line for the user has said before, `invalid_argument` for `limits` or
`times` that make no sense, and what the network's `listen` throws. With `web::https` also
`https_error`: a kept key that is damaged, a file that is something else, a name that no
certificate can have; and what reading or writing the file throws. With an authority's
certificate it is `no_credentials`, `credentials_shut`, `key_open_to_others`,
`bad_credentials` or `certificate_ended`, each after a line with the file's name. With
`web::password` also `password_error`: `malformed_data` for a kept one that the server did
not make, `io_failure` without random numbers; and the same of its file. Nothing that was
kept is written over then. Afterwards nothing that a client does is a failure. What a
handler throws is a 500 to its client, without the text, and a line for the user: one a
second, the last failure of a second with the number of those before it.

When an accept fails for want of a descriptor or of memory, the connections that there are
go on, and who comes waits in the system's queue: the accept is tried again each tenth of
a second. On Linux and Windows a line for the user says so, at most once an hour for each
of the two, with the number of open connections, the limit that is reached and what raises
it: the network's `why_full(io::error, std::span<char>)`.

With `web::h3` also `state_conflict` for a UDP port that is taken or not allowed, after a
line that says so, `out_of_space` when there is no memory for its places, and on more than
one core of a machine without an operating system `invalid_argument` with
`cores_error::h3_port_too_high` for a port from 49152 on, also after a line.

With `web::found_as` a name that is no host name is an `invalid_argument` with an
`mdns::text_error`. What goes wrong with the name later is a line for the user, one in
five seconds at the most, and is tried again; it does not end the server.

On several cores also `invalid_argument` with a `cores_error`: an object that each core
made for itself, or cores that serve one port with different options for https or a
password. What one core throws ends the server on all of them.

## Limits and frames

A connection that waits takes 12.0 KiB of memory with Clang 20 and 6.4 KiB with GCC 14
(1000 connections to `porch_lamp` on Linux, resident memory before and after); half a KiB
more once it has had a request. Its address space is the 16 KiB buffer more.

With 10,000 connections open at once, all of them asked twice by one client on the same
machine, `porch_lamp` has 118 MiB resident over http and `porch_lamp_https` 312 MiB over
https, and an answer takes 54 and 84 us at the median, 91 and 132 at the 99th percentile.
The 10,000 were open after 0.5 s and 11.9 s (Ryzen 9 5950X, WSL2, Clang 20, a load of 3 to
4 from other programs; one run each, started with a soft limit of 1024 descriptors).

Up to 16 connections over `limits::connections` are read for a second, so that they get
their 503; the ones after that are closed.

With `web::password` the frame of a connection over https has 13,448 bytes with Clang, and
7,520 without; GCC keeps such frames in the pool, and only while a request needs them. The
page that asks for the password takes another 5,344 from the pool while it is answered.

## Known hazards

- **`web::from_everywhere` is everybody.** Without `web::password` and `web::https` there
  is no password and no encryption: who reaches the machine reads and uses the server.
- **Who has the password or the cookie can do everything.** It is one for all, and a
  browser keeps the cookie for 400 days. To shut one of them out, remove the password's
  file and start again, which asks everybody anew. There is no limit on guesses: 60 random
  bits are the protection, so a password that a person writes into the file has none.
- **A browser sends the cookie to whoever has the address.** Opened by an address, it goes
  to the machine that has that address next month; opened as `localhost` over http, to
  every program there that serves a page, and a link on any website can cause that. Open
  the server by its name.
- **Over http others read the password** on its way, which is why
  `web::password_over_http` has to be said. The cookie of http is not good over https, but
  the password is: with `web::https` later, remove its file once.
- **Without it, it is every program on this machine**, those of its other users too: the
  system does not keep them from a loopback address.
- **A GET that changes something can be sent by any website.** A page that somebody opens
  may send one to this server, though it cannot read the answer; the server refuses its
  other methods. A route that changes something takes PUT, POST or DELETE.
- **A website can read a server for everybody by a name of its own.** It has that name
  point to the server's address (DNS rebinding), and a visitor's browser then takes the
  server for the website. The server cannot tell such a name from one that its owner gave
  it, so it answers, and takes changes from it too. With `web::found_as` it can, and
  refuses it. With `web::https` the browser stops at the certificate, and with
  `web::password` it does not give that name the cookie.
- **With `web::found_as` a name of the DNS needs `web::called`.** The server answers to
  addresses, names without a dot, and those under `.local`, `.lan`, `.home.arpa` and
  `.internal`. Opened as `http://lamp.example`, or by a router's name for it that ends
  otherwise, as `lamp.fritz.box`, it says 421 until its program allows that name: a page
  with a link to the server's own name, or to its address while it has none. A line, at
  most one a minute, gives the `web::called` to write.
- **A page behind another name is another website's.** Where a server in front changes the
  Host or its port, or a page is opened by one name and asks another, its PUT, POST and
  DELETE are refused until `web::called` has the name of the page.
- **Some other pages of the same machine may change things too.** Without
  `web::from_everywhere` that is every page of this machine, at any port. With it, it is a
  page of the same host and port; one over `http` and one over `https`, each at its usual
  port, are not told apart. A name in `web::called` is allowed at any port.
- **One client can take every place.** There is no limit on connections unless
  `web::limits` sets one; then memory is the limit, or on Linux the program's descriptors
  (the hard limit, which `net-linux` asks for), and a client that says nothing holds a
  place for 30 s (`times::silence`). With `web::h2` it is the same for the 100 requests of
  each connection, without `limits::requests_per_connection`.
- **A client that takes its answer slowly is not ended.** `times::sending` ends one that
  takes nothing. One that takes a byte every 29 s keeps the answer in memory for as long
  as it likes, in each version of HTTP.
- **Over HTTP/3 who vanished is noticed after a minute.** One that goes without a word in
  the middle of a request, or from an event stream, keeps its place for up to 80 s, or
  longer when `times::silence` is over 30 s. One that is there and waits stays.
- **On several cores a client over HTTP/3 that changes its address connects again.** A
  telephone that leaves the house, or a router that gives it another port in the middle:
  the system gives it to another core, which does not know it. Its requests get no answer
  until it gives up and connects anew: by its own patience, and at the latest a minute
  after the last answer (twice `times::silence` when that is longer). A request that was
  running is lost, and the program that sent it decides whether to repeat it. Nobody else
  notices. On one core such a client goes on.
- **On Windows the network card decides which core has a client over HTTP/3.** That a
  client stays with its core rests on the card giving its datagrams to one processor
  (receive scaling, which `SIO_CPU_AFFINITY` follows). Where the system or a power
  profile moves flows to other processors while they are open, the clients of these flows
  lose their connections and connect again; and a card that does not count the ports of
  UDP in its hash brings all clients of one address to one core. An assumption: no real
  card has been tried, only this machine to itself.
- **On several cores, a server that ends on one core alone ends clients of others.** The
  system then divides those over HTTP/3 anew, and who comes to another core has to connect
  again. `net.core().end_all()` ends all, without that. Without an operating system only
  the clients of the core that ended connect again.
- **HTTP/3 needs a UDP port too.** A firewall that lets through TCP alone leaves clients
  with HTTP/2 or HTTP/1.1, and nobody is told. With `web::port{0}` on Linux and Windows
  the server looks for a number that is free for both, among eight at most.
- **A name under `.local` belongs to nobody.** Every machine on the network can say that it
  is the lamp, and take the name or its visitors. With `web::https` a browser that has the
  certificate notices.
- **Two servers that ask for one name can swap it.** The one that starts second is
  `lamp-2.local`, and after a power cut that may be the other one: a bookmark then opens
  the wrong lamp, which only `web::https` notices. The certificate is for `lamp-2.local`
  to `lamp-9.local` too; from `lamp-10.local` on browsers warn, and the line with the name
  says so. Give each server a name of its own.
- **A handler that computes holds up everybody** on its core: with `net::run` that is
  every connection, with `net::run_on_every_core` those that the core has. They do not
  move.
- **On every core, some of what is shared is not seen.** A global variable that a handler
  names itself, a pointer inside a const object, a `mutable` member, what a type with
  `shared_by_threads` does not guard, and a request's arena in a guarded class with a
  constructor, a base class or private members are used by several threads at once, and
  nobody is told.
- **On every core, one server follows another only after the run.** A program that ends
  its server and calls `serve` again at the same port joins the one that other cores still
  have, with its key, its password and its `limits`, or throws `cores_error::not_alike`.
  End all, and call `net::run_on_every_core` again.
- **Who can read the key's file can pose as the server.** On Linux it is made for its user
  alone, on Windows for the user, the system and administrators. At each start the server
  warns when others can read or change it, or own it, and says what helps: on Windows two
  lines to type, with the file's path and the user's name in them. It serves all the same.
  The password's file is looked at too.
- **Where files have no locks, a certificate can be lost.** Servers that start at the same
  moment with one key file agree on what is in it, since one at a time makes it. On a file
  system without locks, such as NFS, or when another program holds the lock for over 2
  seconds, each may write the file once, and one that was not the last serves a
  certificate that no file has: at its next start browsers ask again. No start waits
  longer.

## Not supported

- TLS 1.2.
- Over HTTP/3 the program's `answer_refusal` for a head that is too large (431), for a
  body that is too large for a route that takes it whole (413), for a request that did not
  arrive in time (408), and for one without memory for its head or body (503): these come
  without a body.
- Without https, `Upgrade: h2c`: such a request is answered in HTTP/1.1, as RFC 9113 3.1
  wants. A client of HTTP/2 that is one connection too many gets its refusal in HTTP/1.1.
- Over HTTP/2, more than 100 requests at once on one connection: the client is told so,
  and sends the next one when an answer has come.
- Over HTTP/2, more than 16 KiB of fields in one request, whatever `limits::header_bytes`
  says.
- Asking an authority for a certificate (ACME): certbot or another client does it. A
  certificate is read once, at the start.
- A certificate whose key is not on P-256, such as RSA, and a key file that a group may
  read.
- News from one core to the event streams of the others.

## Verification

- `web_server_clients_test` (10 cases): clients that are slow, silent or gone, that never
  read, that send a hundred requests in one piece, or no HTTP.
- `web_server_caller_test` (4 cases): `web::testing::caller`.
- `web_server_test` (26 cases), on a network that the test makes up: who is served, names
  that only point here, pages of other websites and ports, each limit, failures, lines, a
  port that is not to be had, a machine without other programs, one without descriptors
  or memory for a while, and what its user is told.
- `web_server_at_test` (9 cases): the texts that `web::at` takes, who reaches each kind of
  address, one that the machine has not, a port that is taken there, several cores.
- `web_server_refusals_test` (19 cases): each answer that no handler wrote, in the form of
  the program's `answer_refusal`, from a request that cannot be read to one connection too
  many; a body that a result writes itself; behind a password; a form that does not fit,
  says no type or asks for another status; on several cores.
- `web_server_descriptors_test` (2 cases, Linux): 100 clients of a process with 64
  descriptors, on one core and on three.
- `web_server_front_page_test` (8 cases): what `/` answers for tables with and without a
  front page, a page, groups, filters, parameters, streams.
- `web_server_end_test` (17 cases): the end with idle, half-sent, running, pipelined and
  streaming requests, with a handler that takes no notice, while a finished answer has its
  time before a reset, by both ways at once, and by a Ctrl-C as soon as the server says
  that it serves.
- `web_server_last_word_test` (5 cases): what an HTTP/1.1 handler says at the stop arrives
  with the answer's end, over TLS and native TCP, behind text that the client hasn't read;
  a secure connection that goes leaves its memory to a read that the system still has.
- `web_server_password_test` (25 cases): who gets in and what a stranger gets, learns and
  costs, the page's form, a program's own form, caches, what stays in the file, the lines.
- `web_server_sign_in_test` (17 cases): each way to say the password, the cookie, the
  page, where it leads, what stays on the stack (16 cases where that cannot be looked at).
- `web_server_https_test` (28 cases): who believes the certificate; a kept one after a
  restart, with other names, out of its dates, damaged at each byte, locked, open to
  others, made by two at once; what stays of the key on the stack (26 cases where that
  cannot be looked at); the end during a handshake; clients that speak no TLS; 3,000
  requests on one connection.
- `web_server_h2_test` (7 cases): the same answers and refusals in both versions, the
  limit on requests within one connection, a client that is told a limit, a password for
  one request beside others without it, and the end with a slow page, one that is too
  slow, and an event stream.
- `web_server_h2c_test` (10 cases): without https, HTTP/2's beginning whole and a byte at
  a time, a request that begins like it, `Upgrade: h2c`, clients that say nothing or stop
  in the middle of the beginning, that go or take requests back, and the end with these,
  an idle connection and a slow page.
- `web_server_h2_bounds_test` (16 cases): clients of HTTP/2 whose head, settings or body
  comes slowly, also beside an event stream, that let no answer go, ask nothing more, or
  take requests back whose handlers go on; one that takes back 100 requests and asks 100
  others in one write, and one with a slow line, a large answer and half a head, both
  answered; HEAD without memory; a handler that fails, told.
- `web_server_h2_memory_test` (3 cases): each block of a connection of HTTP/2 refused in
  turn, with a page, a slow handler and an event stream; refused while two handlers run,
  one stream is reset and the other one goes on.
- `web_server_h3_test` (14 cases): the same pages over HTTP/3 and the field that tells of
  it over TCP, with and without `web::h2`; a long page in larger datagrams, and in none
  where the program or the system says no; refusals, a password, the limits on requests
  and on connections of all versions together, and what is told of them; the end with a
  slow page, one that is too slow, an event stream and a quiet client; a UDP port that is
  taken. `web_server_dead_neighbor_test` (1 case): a download over HTTP/3 beside
  connections to addresses where nobody is.
  `web_server_h3_cores_test` (13 cases): each core has its part of the clients; one limit,
  also when all cores take the last places at once, where who is refused had nothing done,
  and beside forged datagrams at one core; a client whose port changes, whose connection
  ends within a minute; cores that start late, never, or end alone; what came too early;
  the last answers; a UDP port that is taken.
  `web_server_h3_gone_test` (8 cases): clients that vanish in a head, in a body and from
  an event stream, whose places come back; a head and a body that never end, answered 408;
  a body that comes slowly, an event stream quiet for an hour and a handler of a minute,
  which are waited for.
  `web_server_h3_many_test` (6 cases): 10,000 clients that stay without a word (1,000 with
  GCC and under sanitizers), each answered again after a minute; forged first datagrams,
  which also close, beside a client over TCP and one over HTTP/3, at a limit and without
  one; and a client that gives its place away, who is told so.
  `web_server_h3_places_test` (9 cases): the places come and go with the clients; the
  limit, 256 unproven ones, each block refused in turn, and memory that runs out and comes
  back; how many handshakes end for a client that proved its address: none where that
  cannot help, and one for want of memory.
  `web_server_h3_memory_test` (4 cases): each block refused in turn, also while one that
  would give its place away has it, and on two cores.
  `web_server_h3_system_test` (3 cases): the sockets of Linux and Windows, on several
  cores too.
- `web_server_given_test` (15 cases): an authority's certificate: a client that believes
  it, texts in place of files, other names, a chain that is missing, has a gap or another
  order, too early, soon over, and each pair of files
  with which the server does not start, with its line, on several cores too; the pages
  that the files were read to.
- `web_server_quiet_test` (4 cases): the pages that 40 connections give back after
  `times::quiet`, over http and https, behind a password and on every core, and that each
  is answered when it asks again; no page before, or with a time that means never.
- `web_server_name_test` (20 cases): a neighbor who opens the server by its name and finds
  it in the list, the names of websites that only point here and where their page leads,
  the line that says how to allow one, a name that is taken, once or again and again, the
  computer's own, a port or a network that is not to be had, one link alone, the
  certificate, the lines.
- `web_server_machine_test` (2 cases): the same on a `net::machine`, over the native
  stack, also while the program itself has the port of names.
  `web_server_machine_cores_test` (4 cases): on four cores of one, who answers, what is
  sold once, the lines, `web::h3` refused at a port that is too high, the end when the
  machine is switched off. As an image, over http and https: `ferry_qemu` in
  `examples/every-core`. `web_server_machine_h3_test` (4 cases): the same machine over
  HTTP/3, whose clients are on another one: with frames lost, a crowd that stays and asks
  again at once, a burst that the machine's rings do not hold, a core whose server ends.
- `web_server_flush_test` (1 case): a handler's `flush()` over HTTP/1.1 that says true has
  given the bytes of the write before it to a `net::machine`'s card.
- `web_server_units_test` (18 cases): what an answer is on its way to the card, counted on
  a `net::machine`: HTTP/2 frames, TLS records, TCP segments, notifications, beside the
  numbers that decision 0293 is to reach; 1, 4 and 16 pipelined requests over HTTP/1.1,
  and that a finished answer doesn't wait for the next one's handler; and what eight
  streams of one HTTP/2 connection make of many small writes, with `io::more`, with
  `io::write`, with one flush among them and with a stream that pauses, and eight and 64
  that write without a pause. An event to one listener leaves in the moment in which it is
  sent, over each version; one to a hundred streams of one connection shares two packets;
  and one that is flushed has left when the flush says so. A client that
  breaks TLS hears the alert, and one that speaks HTTP to HTTPS its page, also with input
  unread.
- `web_server_cores_test` (31 cases), whole servers on the cores of a made-up machine: who
  answers, in both versions, each limit, each line, the key, the password, the name, a
  core that is late, one that throws, one whose program ends its server, what is refused.
  `web_server_together_test` (20 cases): the same counts and lines step by step.
  `web_server_threads_test` (5 cases, Linux and Windows): with real threads.
- `web_server_refused_1` to `web_server_refused_28`: `web::h3` without `web::https` or
  over a network that lacks one of its calls, an object that no handler takes, one that
  each core made, a global one, a request's arena or body that all cores would keep, one
  that a handler or filter would change though it is const, an option that is there twice,
  a name for a server that others cannot reach, a password that goes over http unsaid, an
  `answer_refusal` that nobody would call, and `web::at` with a text that is no address
  and port or beside `web::port` or `web::from_everywhere` do not compile. Mutations:
  `tests/mutations.json`.
- `web_server_memory_test` (7 cases): each block that a plain request of each kind takes,
  refused in turn, then all from there on, and so for a stranger, for the page's form and
  for a name; no page for a buffer or for a secure connection; no memory to begin.
- `web_server_system_test` (4 cases): the system's sockets and files, with `web-client`,
  over http and https; four servers in threads that start at once with one file; that
  https uses the processor's instructions, by its CPU time beside portable code.
- `porch_lamp_runs`, `porch_lamp_name_runs`, `porch_lamp_https_runs`,
  `porch_lamp_home_runs`, `box_office_runs`, `kettle_runs`, `ferry_runs` and
  `greenhouse_runs` (forty requests over one connection, and over forty), asked by curl;
  `porch_lamp_test_runs`. `next_bus_runs`: a curl with HTTP/3 (skipped without one), first
  over TCP and then where that answer sends it. `porch_lamp_signed_runs`: a root, an
  authority below it and the server's certificate, all made by openssl, and curl, which
  believes the root alone.
- `web_server_plain_footprint`, `web_server_nameless_footprint` and
  `web_server_open_footprint`: without `web::https` nothing of TLS or certificates is
  linked, without `web::found_as` nothing of multicast DNS, and without `web::password`
  nothing of that. `web_server_own_footprint` and `web_server_given_footprint`: a server
  that makes its certificate links nothing that reads PEM, and one that is given it
  nothing that makes one. `web_server_password_footprint`: a password alone brings no TLS.
- `serve_probe.cpp` and `machine_probe.cpp` in `tests/freestanding/`: all of it compiles
  for 32-bit boards.
- **Not tested**: a name on a real network at home, with phones that ask.

## Benchmarks

`web_server_bench`: a page of four bytes over a connection that stays, over one of eight,
and over a new one, with client and server in one thread. No numbers from a quiet machine
yet.

`web::serve` in `net::run_on_every_core`, over loopback with 64 connections that stay, on
2026-12-29: Ryzen 9 5950X, Linux 6.18 under WSL2, linux-clang, a load average of 0.99 at
the start. Each processor is a physical core of its own, and the load tool has others.
Requests a second, the median of three runs of 5 s with the lowest and the highest:

| Processors | A page of 6 bytes | A page that computes for some 40 µs |
|---|---|---|
| 1 | 95,156 (94,941 to 98,510) | 23,353 (23,123 to 23,409) |
| 2 | 232,347 (230,259 to 232,762) | 45,599 (45,568 to 46,298) |
| 4 | | 91,211 (90,772 to 92,218) |

Why the small page gains more than twice from the second processor is not known. With its
threads bound to the processors the server was as fast (decision 0289 item 13). To repeat
it: the server under `taskset -c 0,2`, and from other processors
`load URL --connections 64 --threads 6 --seconds 5 --warm-up 5 --runs 3`
(`benchmarks/suite/load`; 4 threads for the page that computes).
