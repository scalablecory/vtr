# Changelog: x509-linux

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: `x509::system_anchors`, the authorities that a Linux system trusts
  (decision 0242), with a usage guide (`USAGE.md`) and an example whose output is checked.
- Known hazards (README): An authority that is only partly trusted counts in full; What the
  administrator added is in the list.
