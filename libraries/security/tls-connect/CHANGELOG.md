# Changelog: tls-connect

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: `tls::connect`, a secure connection to a server by its name, and
  `tls::over`, the same over a connection that is open already (decision 0261).
- For tests: a server's end with the certificate and the manners that a test wants.
- Known hazard (README): The network outlives a stream by a second.
