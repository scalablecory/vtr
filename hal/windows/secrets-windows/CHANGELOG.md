# Changelog: secrets-windows

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New (decision 0279): the calls of `secrets` over Windows' files and its console.
- Known hazards (README): "A program under some terminals sees a pipe." and "A lock that
  may not be made looks taken."
