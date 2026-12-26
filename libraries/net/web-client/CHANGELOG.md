# Changelog: web-client

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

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
- Known hazard (README): An address from a stranger reaches your own network.
- Known hazard (README): A kept connection trusts its server a little.
