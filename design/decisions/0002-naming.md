# 0002: Naming

- Status: accepted
- Date: 2026-12-06
- Phase: 0
- Governs: `cmake/vtr.cmake`, `hal/`, `libraries/`, `platforms/`

## Decision
- Project name: `vtr`.
- C++ namespace: `vtr`, with one nested namespace per library where names would collide
  (`vtr::io`, `vtr::exec`, `vtr::net`, `vtr::http`, `vtr::sim`, `vtr::uring`, ...).
- Library directory `libraries/<name>/`, driver `drivers/<name>/`, platform
  `platforms/<name>/` (directories since amended: `libraries/<area>/<name>/` by 0024,
  drivers and host-OS code in `hal/` by 0025). Names are lowercase, hyphenated (`async-io`).
- CMake target `vtr_<name_with_underscores>` with alias `vtr::<name>`; package name
  `vtr-<name>`; headers under `include/vtr/<name_with_underscores>/`.
- Header files `.hpp`, sources `.cpp`, lowercase snake_case identifiers in the style of the
  standard library; template parameters and concepts as in the standard library.

## Consequences
`vtr::async-io` is not a valid C++ token sequence but is a valid CMake alias; the header
directory is `vtr/io/` for brevity and the namespace `vtr::io`. Exceptions to the
directory/header rule are listed in each library README.
