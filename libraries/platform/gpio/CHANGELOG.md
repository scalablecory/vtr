# Changelog: gpio

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- First version (phase 13f, decision 0088): static and run-time pin indexes, `bank_bit`,
  `claims`, the digital input, output and toggle concepts, pin mux and pad concepts,
  `mmio_pin` for set/clear/level register layouts, edge interrupts as an awaitable
  (`edge_latch`, `edge_awaiter`), a simulated bank with faults, and the contract suite.
- Known hazards: edges are latched, not counted.
