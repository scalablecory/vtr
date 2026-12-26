# Changelog: web-client

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: `web::client`, which asks a web server by its address over http and https,
  and `web::answer` (decision 0261).
- The example `report` says so when the file of the authority cannot be read; a directory
  ended it with an exception that nobody caught.
- It runs on Windows, over `net-windows`; `trains` and `fetch` print the same there.
- A program that gives a `web::answer` or its client back out of `net::run`, whose network
  is gone then, no longer compiles, and the message says what to give back instead.
- `web::error::local_name`: a name under `.local`, which this network does not ask anybody
  for, is told apart from one that does not exist.
- The guide tests its programs on a network that the test makes up, with a web server of a
  few lines (`network-testing`).
- Known hazard (README): An address from a stranger reaches your own network.
- Known hazard (README): A kept connection trusts its server a little.
