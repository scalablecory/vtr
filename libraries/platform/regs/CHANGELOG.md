# Changelog: regs

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `describe(fault_kind)`: what the simulated space would not accept, in words.
- `USAGE.md`, the usage guide, with four examples that replace the one that only called the
  API. The README has the common sections and says which operations a write-only register's
  field and a self-clearing register allow. Its hazards are titled, two of them new: inside
  its callback `modify` can set every field, flags too; `modify`, `set`, `clear` and
  `trigger` on a read-write register are a read and a write.

## 0.1.0 (2026-12-09, phase 8)

- Experimental: typed registers and fields with access policies (ro, wo, rw, w1c, w1s, rc, sc) checked at compile time; `block` over a bus with `read`, `write`, `modify`, `get`, `set`, `clear`, `trigger`; backends `mmio_bus`, `fixed_mmio_bus`, `traced_bus` and the simulated `sim_space`.
