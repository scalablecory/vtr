# Changelog: allocators-windows

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- First version (decision 0210): `virtual_provider`, the Windows memory provider over
  VirtualAlloc2, and the system page source of every Windows program
  (`vtr::system-pages`, which `vtr::allocators` links).
- A usage guide (`USAGE.md`), with an example whose output is checked.
- Known hazards (README): Memory is charged when it is allocated;
  A small region takes 64 KiB of addresses;
  The system page source keeps the address space of its peak.
