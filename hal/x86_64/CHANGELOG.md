# Changelog: x86_64

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (2026-12-08, phase 7)

- Experimental: split out of `platforms/x86_64-uefi` 0.3.0 (decision 0025), namespace `vtr::x86_64`. `setup_cpu` takes the image's section layout instead of reading linker symbols; TSC calibration takes the firmware delay as a callable (`calibrate_tsc`); a fatal exception panics through `vtr_panic_handler` instead of calling the platform's `finish`. The entropy instructions and the clock arithmetic also build for the host, where `x86_64_entropy_test` runs this CPU's RDSEED/RDRAND through the entropy contract.
- Phase 7 review fixes (2026-12-09): `tsc_scale` conversions saturate (a far deadline wrapped into the past, and the idle loop spun); RAM is mapped up to `max_mapped_ram` without the GiB count wrapping; `format(nullptr, 0)` counts instead of printing to the serial port (`x86_64_console_test`).
