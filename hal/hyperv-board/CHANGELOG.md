# Changelog: hyperv-board

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: `hv::board`, a virtual machine on Hyper-V as `net::machine` takes it, and
  `hv::testing::board`, the same on a simulated host in a simulated office (decision
  0269). The usage guide has a clipboard for a network, which `examples/clipboard` boots.
- Known hazards (README): A `static` board never leaves the bus. A host that falls silent
  is no failure of the program's. Between two networks the machine may be off the bus.
