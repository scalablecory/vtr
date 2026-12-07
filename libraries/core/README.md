# core

Status: experimental (0.1.0).

The few facilities every other library needs and nothing else: `VTR_ASSERT` and
`vtr::panic` (decision 0004), intrusive list and queue hooks, and network/little-endian
loads and stores. Header-only, freestanding, no allocation, no global state.

- Ownership: intrusive containers never own their elements; an element must be unlinked
  before destruction (`intrusive_list` asserts empty on destruction).
- Concurrency: none; single owner.
- Pay-for-use: header-only; nothing is instantiated unless used.
- Panic: hosted builds print and `abort()`; freestanding builds call
  `vtr_panic_handler`, which the platform defines.
