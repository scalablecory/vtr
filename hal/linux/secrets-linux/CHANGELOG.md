# Changelog: secrets-linux

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New (decision 0279): the calls of `secrets` over Linux's files and terminals.
- Known hazards (README): "A lock is not seen on every network drive." and "A folder that
  cannot be listed is not flushed."
