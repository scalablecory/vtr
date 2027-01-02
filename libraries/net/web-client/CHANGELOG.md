# Changelog: web-client

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Changed behaviour: `web::error::head_too_long` is about one head. Any number of 1xx heads
  before an answer is read over, and none leaves memory taken.
  Usage guide unchanged: it shows no such server.

- Experimental: `web::client`, which asks a web server by its address over http and https,
  and `web::answer` (decision 0261).
- The example `report` says so when the file of the authority cannot be read; a directory
  ended it with an exception that nobody caught.
- It runs on Windows, over `net-windows`; `trains` and `fetch` print the same there.
- New: `client_error::certificate_distrusted`, for a server that the system distrusts. On
  Windows its lists are looked at, and Windows is asked for an authority that is missing.
- New: `client_options::exactly`, one certificate that the server has to have, by its
  bytes or its fingerprint, in place of any authority, after a redirect too;
  `web::error::certificate_not_the_one`. Such a client refuses an http address, where
  anybody could answer, before it sends anything: `web::error::exactly_without_https`.
- A program that gives a `web::answer` or its client back out of `net::run`, whose network
  is gone then, no longer compiles, and the message says what to give back instead.
- `web::error::local_name`: a name under `.local`, which this network does not ask anybody
  for, is told apart from one that does not exist.
- `web::error::no_cable`, `no_address`, `no_name_server` and `not_running`: this machine's
  own trouble, in place of a server that is silent or hung up, on a network that knows it.
- The guide tests its programs on a network that the test makes up, with a web server of a
  few lines (`network-testing`).
- An https connection is kept for the next request, as a plain one is, and every one that
  is kept goes by itself when its time is over: 90 seconds, `client_options::keep_for`, or
  less when the server says so. A POST may use one whose last request is less than a
  second old.
- `web::error::maybe_done`: what is not to be sent twice went out, and no answer came. It
  takes the place of `cut_off`, `no_memory` and this machine's own trouble there.
- An answer that outlives its client ends the program and says so.
- `web.post(address, web::file("garden.jpg"))`: what is sent may come in pieces, from a
  file or a class of the program's own, and never lies in memory whole. A program that
  sends none so has none of its code. `web::piece_source`, `web::file`,
  `web::file_error`, `web::error::body_too_short`.
- A server that says no before it has all of a large body is heard, and is sent no more; a
  413 was a connection that broke.
- The connection of an answer without a body, to a HEAD or a DELETE, is kept too.
- `options.extra = {{"Accept", "text/plain"}}` no longer compiles: the list was gone after
  its line. Write it in the call, or keep an array; none is `web::fields()`.
- https uses the processor's instructions for AES where the network says that it has them,
  as a system's does: a small request on a kept connection takes 31,400 instructions of
  the client, not 386,400.
  Usage guide unchanged: no program has to do anything for it.
- Known hazard (README): An address from a stranger reaches your own network.
- Known hazard (README): A kept connection trusts its server a little.
