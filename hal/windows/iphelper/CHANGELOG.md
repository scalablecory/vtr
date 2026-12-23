# Changelog: iphelper

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: name servers, the default route's interface, an interface's addresses and a
  watch for changes, from Windows' IP Helper API.
- Known hazards (README): Destroying a watch inside its own call never ends. A read holds up
  its thread for milliseconds.
