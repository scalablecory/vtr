# Changelog: net-linux

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: `net::system_network`, a Linux system's network as one object, and
  `net::run`, which starts a program on it (decision 0261).
- A network that goes lets coroutines that nobody counts end first, whose stream was
  closed. When an operation is still under way after a second on a stream or socket that
  is open, it panics and says so; a coroutine that receives again and again kept it for
  good.
- The guide says how its programs run on Windows.
- The guide tests its programs on a network that the test makes up (`network-testing`),
  one of them for an hour of its time.
- Known hazard (README): Two networks in one program are two loops.
