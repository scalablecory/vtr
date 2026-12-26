# Changelog: web-client

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: `web::client`, which asks a web server by its address over http and https,
  and `web::answer` (decision 0261).
- Known hazard (README): An address from a stranger reaches your own network.
- Known hazard (README): A kept connection trusts its server a little.
