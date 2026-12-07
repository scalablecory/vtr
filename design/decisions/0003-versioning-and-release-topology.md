# 0003: Versioning and release topology

- Status: accepted
- Date: 2026-12-06
- Phase: 0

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

## Consequences
CI builds each library standalone (`tools/ci.sh standalone`) so hidden in-tree coupling is
caught.
