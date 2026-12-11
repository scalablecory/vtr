# Changelog: block

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New (decision 0050): `block::memory_device`, a simulated block device with a volatile
  cache and power-loss injection (unflushed writes lost, torn or reordered), bit flips,
  failing ranges, stalls; `block::slice`, a window onto part of a device.
