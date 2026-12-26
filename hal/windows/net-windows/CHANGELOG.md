# Changelog: net-windows

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: `net::system_network`, a Windows system's network as one object, and
  `net::run`, which starts a program on it (decision 0261), with `net-linux`'s names.
- `system_network::ctrl_c`, which waits for Ctrl-C or Ctrl-Break, and `tell`, which prints a
  line for the person at the console.
- `system_network::read_secret` and `write_secret`, as `net-linux` has them: a small file
  for its user, the system and administrators, replaced whole. `lock_secret` lets one
  writer at a time look at it and replace it. A file in a directory that is missing is no
  file.
- Known hazard (README): Two networks in one program are two loops.
- Known hazard (README): A refusal takes two seconds.
- Known hazard (README): A good https server can be refused.
- Known hazard (README): Windows' firewall asks about a listener that others can reach.
