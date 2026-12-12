# Changelog: partition

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New (decision 0051): GPT (both headers, CRC-32) and MBR (with logical partitions)
  read from any `io::block_device`; table builders for tests and image tools.
