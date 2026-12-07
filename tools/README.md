# tools

Development tooling. Unlike the libraries, tools may use third-party dependencies.

Planned:

- `image-builder/`: turns a linked application into a bootable or flashable image (Phase 3).
- `test-runner/`: boots images under QEMU and asserts on serial and network behavior
  (Phase 3); later drives Hyper-V and hardware runs.
- Footprint and dependency-rule checkers used by CI (Phase 0).
