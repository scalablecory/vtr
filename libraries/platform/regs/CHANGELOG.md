# Changelog: regs

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (2026-12-09, phase 8)

- Experimental: typed registers and fields with access policies (ro, wo, rw, w1c, w1s, rc, sc) checked at compile time; `block` over a bus with `read`, `write`, `modify`, `get`, `set`, `clear`, `trigger`; backends `mmio_bus`, `fixed_mmio_bus`, `traced_bus` and the simulated `sim_space`.
