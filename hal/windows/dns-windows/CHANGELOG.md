# Changelog: dns-windows

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: `dns::system_resolver` for Windows (decision 0248), names to addresses
  with the servers and suffixes of the network adapters and the hosts file, with a usage
  guide (`USAGE.md`) and the programs `dns_windows_host` and `dns_windows_knock`, whose
  output is checked.
- A hosts file over 4 KiB has a table of its names, made in short steps. A lookup searched
  the whole text, which held the loop for milliseconds with 100,000 lines.
- Known hazards (README): Questions go out as they are; It does not know the rules for
  single domains; A look at the system stops the loop; An answer is not proof.
