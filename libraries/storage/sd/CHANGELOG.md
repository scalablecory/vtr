# Changelog: sd

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- First version (phase 13b, decision 0080): SD memory cards as an `io::block_device`
  over an `sd::host_controller`: initialization of version 1 and 2, SDSC and SDHC/SDXC
  cards, CSD and CID parsing, single and multi-block reads and writes with the stop and
  busy rules, recovery after failures and cancellation, time limits on every command; a
  simulated card and host for tests.
