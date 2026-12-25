# Changelog: dns-linux

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: `dns::system_resolver` (decision 0248), names to addresses with this
  system's name servers and hosts file, with a usage guide (`USAGE.md`) and the programs
  `host` and `knock`, whose output is checked.
- Known hazards (README): It needs a kernel with IPv6; A slow `/etc` stops the loop; An
  answer is not proof; A file that is written in place can be read half.
