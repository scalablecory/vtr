# Changelog: partition

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New (decision 0051): GPT (both headers, CRC-32) and MBR (with logical partitions)
  read from any `io::block_device`; table builders for tests and image tools.
- Phase 12 storage review (2026-12-11): an unpartitioned FAT or exFAT volume whose boot
  code fails the MBR checks is `kind::none`, not an error (P12S-4); a logical partition
  covering the next EBR, and a GPT usable range covering a header, are refused (P12S-31).
