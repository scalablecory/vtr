# Changelog: x509-windows

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: `x509::system_anchors`, the authorities that a Windows trusts for servers
  (decision 0242), with a usage guide (`USAGE.md`) and an example whose output is checked.
- Known hazards (README): A good server can be unknown here; Microsoft's own list
  of distrusted certificates is not read; What the administrator added is in the list.
