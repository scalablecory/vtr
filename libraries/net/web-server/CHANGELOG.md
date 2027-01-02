# Changelog: web-server

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Changed: a secure connection on a `net::machine` holds no buffer of the network's while
  its client is silent in the middle of a TLS record.
Usage guide unchanged: no call changed.

- Changed: a connection of HTTP/3 takes some 32 KiB where it was 125, and has as many
  requests at once as its client asks for, each with its own memory, where it was 100 at
  most: set `limits::requests_per_connection` for a bound.
- **Fixed: on a `net::machine` the program ended with a panic when `web::serve` returned
  while a client had not acknowledged its answer yet** (netstack gives the answers'
  buffers back at the close now). Linux and Windows were not affected.
- Changed: a connection of HTTP/2 holds some 5 KB more than one of HTTP/1.1 where it was
  131 KB, and has as many requests at once as its client asks for, each with its own
  memory, where it was told 100: set `limits::requests_per_connection` for a bound.
- Changed: without memory the program ends (decision 0295), also when a handler throws a
  `std::bad_alloc`: no 503, no closed connection, and no `out_of_space` from `serve`. The
  guide's first program includes `vtr/allocators/new_or_crash.hpp`.
- `web::h3` sends long answers in datagrams of 1,444 bytes where the path to the client
  takes them and the network's socket never cuts one into fragments
  (`io::whole_datagram_socket`: Linux and Windows). `web::h3_in_small_datagrams`, in its
  place, keeps all at 1,200 and links nothing of the search.
Usage guide unchanged: nobody has to choose, and nothing else of `web::h3` changes.
- New: `times::quiet`, a second. A connection of HTTP/1.1 that nobody has asked anything
  for so long gives its read buffer back, and over https 64 KiB of its pages, until
  something comes. A secure connection has 72 KiB of pages while it is busy, 8 more.
- Fixed: a server on every core whose handlers take no object of the program's did not
  compile with GCC's `-Wunused-but-set-variable` as an error.
- The server's end also closes a connection at once whose read for the next request began
  beside the handler of the last one, as `http`'s do now.
Usage guide unchanged: "The end" there says so of every connection that waits.
- Fixed: with `web::https` the pages of a connection went back at once, though the system
  might still write into them after a handler had given up a read of the body. They go back
  when that read has ended.
Usage guide unchanged: no call changed.
- Fixed: the server's end took the time away in which a finished answer arrives before the
  reset that cuts the next one (HTTP/1.0 without a length), so its client lost both. It
  took the time behind the last answer away too, when that request had come together with
  the one before. And what a client sent behind its last answer was counted as a request
  that the end waits for.
Usage guide unchanged: "The end" there promises that open answers arrive.
- The end cuts a connection of HTTP/2 through `http2::server_config::cut` and no stream of
  its own: nothing that a user sees changes.
Usage guide unchanged: for that reason.
- Changed behaviour: over HTTP/1.1 what an event stream or another handler still writes at
  the server's end goes out, for `times::last_answers` at most. The end cut it, so a last
  event could be lost.
Usage guide unchanged: "The end" there says that open requests have up to five seconds.
- Fixed: the end cut the answer that says that there is no room, and the reading behind
  it. The end waits for it, up to a second.
- Changed behaviour: who has sent a part of the password page's form when the server ends
  gets a 503. The connection closed without a word.
Usage guide unchanged: it says nothing of a form that is cut.
- Changed behaviour: over HTTP/2 an event stream whose handler returns at the server's end
  ends as a whole response. Its client saw a reset.
- Changed behaviour: over HTTP/1.1 the server closed each connection after 1,000 requests,
  which no option could change. Now it closes none for that, unless
  `web::limits::requests_until_close` says after how many.
Usage guide unchanged: a server like the guide's has no reason to close a connection.
- `web::port{0}` with `web::h3` starts on Linux and Windows whatever UDP ports others
  have: the port is one that is free for TCP and UDP. Windows keeps blocks of numbers back
  for UDP, and a server that got one of them did not start.
Usage guide unchanged: the call is the same.
- `web::h3` on every core of a computer without an operating system. There a port from
  49152 on is refused at the start with several cores (`cores_error::h3_port_too_high`, in
  the place of `h3_on_one_core`). A network of several cores without `bind_beside` does not
  compile, and says so.
Usage guide unchanged: the call is the same.
- `web::h3` over a network without `hold_datagrams` does not compile, and says so. It served
  before, and lost most clients of a crowd without a word.
Usage guide unchanged: every network of vtr has the call.
- `web::serve` runs on every core of a computer without an operating system, with
  `net::run_on_every_core` of `net-config`. It says where it serves once its address is
  there, and with how many cores. What one core throws for a key or a password, the others
  throw with the same kind, code and text.
- `web::h3` on every core, on Linux and Windows: one UDP port, whose clients the system
  divides between the cores. New hazards: "On several cores a client over HTTP/3 that
  changes its address connects again", "On Windows the network card decides which core has
  a client over HTTP/3" and "On several cores, a server that ends on one core alone ends
  clients of others".
- `web::h3`: HTTP/3 beside the versions over TCP, on the UDP port of the same number, with
  the same routes, limits, times and end. Its connections take memory as they
  come, and forged datagrams keep nobody out. `examples/next_bus.cpp` and a section of the
  guide show it.
- New hazards: "Over HTTP/3 who vanished is noticed after a minute" and "HTTP/3 needs a
  UDP port too".
- `web::h2`: HTTP/2 beside HTTP/1.1 at the same port, over https and, for clients that
  begin with it, without. `web::limits::requests`
  counts each request of a connection, and a password lets in the request that has it.
  `limits::requests_per_connection` is told to the client, and counts the handlers of
  requests that were taken back; nothing bounds it by default but the 100 places of a
  connection. `examples/greenhouse.cpp` and a section of the guide show it.
- New hazard: "A client that takes its answer slowly is not ended".
- An object with `answer_refusal` (`web/refusals.hpp`), given to `web::serve`, writes the
  body of the server's refusals too: a name that is not its own, another site's page, no
  room. `examples/box_office.cpp` and a section of the guide show it.
- `web::at{"10.0.0.7:8443"}`: one address of the machine, IPv4 or IPv6, and the port
  there, also from a text that is known only when the program runs.
- `web::https` takes a certificate that an authority signed: `web::from_files` with the
  two files that certbot writes, `web::from_pem` with their texts. A pair that browsers
  would refuse does not start, and says what is wrong with which file; a chain with a gap,
  and a certificate that should have been renewed by now, are told when it starts.
  `examples/porch_lamp_signed.cpp` and a section of the guide show it, and
  `examples/copy_certificate.sh` copies the files for a server that isn't root.
- Experimental: `web::serve`, a web server in one's own program, over plain HTTP
  (decision 0261), with its options `port`, `from_everywhere`, `called`, `limits`,
  `times`, `tells` and `arenas_from`, and `serve_error`.
- `web::testing::caller`, with which a program tests its own API.
- `web::https`: TLS 1.3 with a certificate that the server makes for itself, and
  `web::kept_in`, which keeps it in a file or in a place of `kept::value`. Who asks over
  plain HTTP there is told to write `https://`.
- `web::found_as`: the server has a name under `.local` while it serves, says it on the
  console, and is in the list of the web servers around. `examples/porch_lamp_name.cpp`
  and a section of the guide show it. With the computer's own name it says after two
  seconds that it waits whether the computer answers for that itself, and has it after
  eight.
- Known hazard (README): A name under `.local` belongs to nobody.
- With both, the certificate is also for the names that `web::found_as{"lamp"}` gets when
  others are called lamp, `lamp-2.local` to `lamp-9.local`. A certificate that was kept
  before is made anew once, with its key, and browsers ask once more; names in
  `web::called` have about half the room beside it.
- `/` leads to the first page of a table that has nothing there (302): the first GET
  without a parameter, a predicate, a stream and a `web::filter` before it. The server's
  lines have that page's address.
- Fixed: a table with a `web::filter` did not compile with `web::serve`.
- A line says which port is taken, or not allowed, before `serve` throws.
- Known hazard (README): Two servers that ask for one name can swap it.
- `web::password`: only who has the server's password gets in. The server makes it, keeps
  it in a file or in a place of `kept::value` (`web::kept_password`), and shows a browser
  a page that asks for it; a program sends it with each request. `web::password_over_http`
  says that it may go over http, `web::password_error` why there is none.
  `web::testing::caller` signs in by itself, and its `stranger()` does not.
  `examples/porch_lamp_home.cpp` and a section of the guide show it.
- With `web::https` a line gives the beginning and the end of the certificate's
  fingerprint, as a browser writes them.
- Known hazard (README): Who has the password or the cookie can do everything.
- Known hazard (README): A browser sends the cookie to whoever has the address.
- Known hazard (README): Over http others read the password.
- An object that no handler takes, and an option that is there twice, do not compile.
- A usage guide, `USAGE.md`, with its programs: `porch_lamp`, `porch_lamp_https`, `kettle`
  and `porch_lamp_test`.
- Known hazard (README): Who can read the key's file can pose as the server.
- Known hazard (README): `web::from_everywhere` is everybody.
- Known hazard (README): Without it, it is every program on this machine.
- Known hazard (README): A GET that changes something can be sent by any website.
- Known hazard (README): A website can read a server for everybody by a name of its own.
- Known hazard (README): A page behind another name is another website's.
- Known hazard (README): Some other pages of the same machine may change things too.
- Known hazard (README): Where files have no locks, a certificate can be lost.
- Known hazard (README): One client can take every place.
- `web::found_as` links in an image without an operating system, which has no `strcmp`.
Usage guide unchanged: it is about programs on Linux and Windows.
- With `web::found_as` a request for a website's name is refused with 421, also on a
  server for everybody: such a name can only be pointed here to read and use the server.
  Its page has a link to the server's own name, and a line, at most one a minute, says how
  to allow the name.
- Of a key's or a password's file that others can open, a system can say what helps
  (`secret_file::mend`), which is told in lines of its own; on Linux the line is as it
  was. On Windows the server looks at such a file now, and one lock serves all files of a
  folder.
- Fixed: "serving on" was told before the server listened for Ctrl-C, which then ended the
  program without its last lines when it came at once.
- When no connection gets in for want of a descriptor or of memory, a line says so on
  Linux and Windows, with the limit that is reached and what raises it.
- `web::https` encrypts with the processor's instructions for AES-GCM, which it asks the
  network for; it ran portable code, some thirty times slower. On a network without
  `crypto_features` a line says so at the start.
Usage guide unchanged: a program writes nothing for it.
- On every core of a Linux or Windows machine, under `net::run_on_every_core`, the servers
  of the cores are one: `web::limits` counts all, there is one key, one password and one
  name, and each line comes once (`cores_error` for what is refused). A program that stops
  its `serve` ends it on its own core, and a line says that the others go on.
- An object that is const can be given to `serve`, for handlers that take it as const.
- Known hazard (README): On every core, some of what is shared is not seen.
- Known hazard (README): On every core, one server follows another only after the run.
- Known hazard (README): With `web::found_as` a name of the DNS needs `web::called`.
- Known hazard (README): A handler that computes holds up everybody.
