# Changelog: malloc-shim

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Without memory the program ends, as `gheap` says (decision 0295). Null and `errno` are
  left for what no machine could serve, such as a product that overflows.
- Known hazard (README): A program without memory ends.
- A usage guide (`USAGE.md`), and an example that runs a faulty program with the library
  preloaded.
- Experimental: the C allocation functions over the general heap, to link or to preload
  (decision 0205, item 2). A test and benchmark vehicle.
- Known hazards (README): A block freed twice ends the program; A forked child keeps the
  other threads' free memory; A program's memory comes in large pieces.
