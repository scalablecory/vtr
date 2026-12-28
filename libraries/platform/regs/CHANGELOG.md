# Changelog: regs

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `sim_space::add` panics when every slot is used. It returned false, which models passed
  over, and the register that was missing answered as if it were not in the chip.
  Usage guide unchanged: its models have room for their registers.
- Fields are values too, with the access of their bits (decision 0250): `reg<0x10,
  std::uint32_t, access::rw, w1c<29, 30>>` and `static constexpr bit<0> enable{};`, used
  as `block.get(enable)`, `block.set(enable(true), speed(3))`, `clear` and `trigger`. The
  fields that are types work as before.
- `wait_until` (`wait.hpp`), a wait with a bound on any clock; `array` and `at`
  (`array.hpp`), groups of registers; `on_read` and `on_write`, a model's hooks as lambdas.
- Refused now: `get`, `clear` and `trigger` of a flag that a read-write register does not
  list in `fields`; `set` of a flag or a read-only field in a `modify` callback that takes
  `auto&`. It gets a `change<R>`, which is a `value<R>`.
- Hazards: "An undeclared flag is cleared" and "A callback of `modify` that takes
  `value<R>&`" are narrower than before; new, "A register that mixes the two forms".
- It uses `core`, for the panic of `at`.

- `describe(fault_kind)`: what the simulated space would not accept, in words.
- `USAGE.md`, the usage guide, with four examples that replace the one that only called the
  API. The README has the common sections and says which operations a write-only register's
  field and a self-clearing register allow. Its hazards are titled, two of them new: inside
  its callback `modify` can set every field, flags too; `modify`, `set`, `clear` and
  `trigger` on a read-write register are a read and a write.

## 0.1.0 (2026-12-09, phase 8)

- Experimental: typed registers and fields with access policies (ro, wo, rw, w1c, w1s, rc, sc) checked at compile time; `block` over a bus with `read`, `write`, `modify`, `get`, `set`, `clear`, `trigger`; backends `mmio_bus`, `fixed_mmio_bus`, `traced_bus` and the simulated `sim_space`.
