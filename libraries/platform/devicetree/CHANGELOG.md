# Changelog: devicetree

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- A property length from 0xfffffffd up is refused where `size_t` is 32 bits: its padded
  length wrapped to 0, so parse accepted it and the accessors read ~4 GiB past the blob
  (M3 review M3A-2). The check (`detail::value_fits`) is computed in 64 bits and tested
  with a 32-bit size type on the host.
- `node::range(i)`: the entries of `ranges` (child addresses of one to three cells, a PCI
  phys.hi kept apart), fuzzed with the rest; the AArch64 platform reads the PCI host's
  windows with it (decision 0039).

## 0.1.0 (2026-12-09, phase 8)

- Experimental: a validating, allocation-free reader of flattened device trees (version
  16 and 17): paths, compatibles, phandles, `reg` with the parent's cell counts, typed
  property access.
