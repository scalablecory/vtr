# Changelog: gheap-windows

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- A program that Windows gives no memory ends, as `gheap` says (decision 0295); `allocate`
  never returns null.
- First version (decision 0256 item 26): `general_heap`, the heap of a Windows process over
  `allocators-windows`' provider, with keys from `BCryptGenRandom`.
- Known hazard (README): "Memory given back is still charged"
- Known hazard (README): "Not from `DllMain`, nor from destructors at the end of a DLL"
- Known hazard (README): "Each program and DLL has a heap of its own"
- Known hazard (README): "Idle threads keep memory"
