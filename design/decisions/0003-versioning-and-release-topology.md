# 0003: Versioning and release topology

- Status: accepted
- Date: 2026-12-06
- Phase: 0
- Governs: `cmake/`, `hal/`, `libraries/`, `platforms/`, `tools/`

## Context
Libraries are released independently from one repository.

## Decision
- Each library has its own semantic version in its `project(... VERSION x.y.z)` call and its
  own `CHANGELOG.md`. All start at `0.1.0` and are experimental while `0.x`.
- Release tags are `<library>-v<version>` (for example `buffer-v0.1.0`).
- A library depends on sibling libraries by name; when built inside the tree it uses the
  sibling sources, when installed it uses `find_package(vtr-<dep>)`. Each library installs an
  exported CMake package config.
- Breaking changes in a dependency bump the dependent's minimum required version, not a
  lockstep release.

## Amendment (2026-12-07, M1b; owner's choice)
Three status levels, stated with the version on each README's first `Status:` line:
- **experimental** (`0.1.x`): a correct, tested subset; the release criteria are not
  all met.
- **preview** (`0.2.0` and later `0.x`): meets the release criteria for the scope of the
  milestone that raised it (M1b for the M1-path libraries, `plan/milestones.md`); the API
  may still change, with each change in the library's `CHANGELOG.md`.
- **stable** (`1.0.0` and later): an API commitment under semantic versioning. Needs the
  license that decision 0001 leaves open.

Every level stays unlicensed and unreleased while decision 0001 stands. A raise bumps the
minor version and adds a changelog entry. `tools/check-release` checks that the status line
names a level and the `project()` version, and that the changelog has an entry for it.

## Consequences
CI builds each library standalone (`tools/ci.sh standalone`) so hidden in-tree coupling is
caught.
