# Changelog: gheap

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: `block_page<Sync, Hardening>` (decision 0205 items 3, 4 and 8), a page of
  equal blocks its owner allocates from and any heap frees to, with the single-core and
  unhardened shapes held to hand-written size by `gheap_page_footprint`. There is no heap
  around it yet.
- Known hazards (README): Misuse is not detected; Remote frees wait for the owner.
