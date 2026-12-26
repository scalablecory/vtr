# Changelog: web-server

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: `web::serve`, a web server in one's own program, over plain HTTP
  (decision 0261), with its options `port`, `from_everywhere`, `called`, `limits`,
  `times`, `tells` and `arenas_from`, and `serve_error`.
- `web::testing::caller`, with which a program tests its own API.
- Known hazard (README): `web::from_everywhere` is everybody.
- Known hazard (README): A GET that changes something can be sent by any website.
- Known hazard (README): A handler that computes holds up everybody.
