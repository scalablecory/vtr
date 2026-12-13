# Changelog: sd

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- First version (phase 13b, decision 0080): SD memory cards as an `io::block_device`
  over an `sd::host_controller`: initialization of version 1 and 2, SDSC and SDHC/SDXC
  cards, CSD and CID parsing, single and multi-block reads and writes with the stop and
  busy rules, recovery after failures and cancellation, time limits on every command; a
  simulated card and host for tests.
- Review 2026-12-12 (P13BS-1, 2, 3, 9, 14, 15, 16): every CMD13 after a write is checked
  for error bits, also in `prg`; CMD55 needs APP_CMD and ignores the previous command's
  ILLEGAL_COMMAND (version 1 cards); CMD3's R6 status bits fail init; a refused `init()`
  changes nothing; a failed read's lease comes back without partial blocks; a lost card
  is checked and identified again on the next request (`reidentified`). The card model
  gains programming errors, CMD55 without APP_CMD, R6 status and `power_cycle()`.
