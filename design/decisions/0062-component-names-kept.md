# 0062: Directory, include-path and namespace mismatches kept, with a mapping table

- Status: auto-accepted (decided by Claude under the owner's delegation, 2026-12-11; in force
  until the owner says otherwise)
- Date: 2026-12-11
- Phase: 12
- Governs: `libraries/README.md`

## Context
The navigability review (`plan/reviews/2026-12-11-navigability.md`, finding 6 and
recommendation 8) found four directories whose include path differs (`async-io` is
`vtr/io/`, `executor` is `vtr/exec/`, `simulation` is `vtr/sim/`, `netstack` is
`vtr/net/`) and several namespaces that differ from their component (`allocators` is
`vtr::alloc`; `buffer`, `core`, `coro` and `pools` share plain `vtr`; `random-linux`
installs into `vtr/random/`). An agent that knows to ask `tools/check.py list` gets the
answer; one that guesses `<vtr/async_io/...>` or `vtr::executor::` from the directory
name does not.

Decision 0035 (2026-12-09) kept seven of these names and made `check.py list` and each
README's first lines the index. The review asked again, now that more readers are agents
working from the directory tree, and found the index not where they look first: a
reader walking `libraries/` sees directories, not README headers.

## Alternatives
- **Rename to match.** Directories `io`, `exec`, `sim`, `net` (or include paths and
  namespaces renamed to the directory names). Renaming a directory alone would make the
  directory match the include path, but `vtr::executor` the target would then sit in
  `libraries/io/exec/`, so the target names change too. Targets are published: the
  M1-path libraries are released standalone at preview 0.4.0 (decision 0003) and their
  `find_package` consumers name `vtr::async-io`, `vtr::executor`, `vtr::simulation`,
  `vtr::netstack`. Changing include paths or namespaces touches every include and call
  site: `git grep -l` finds 172 files that include `<vtr/io/`, `<vtr/exec/`, `<vtr/sim/`
  or `<vtr/net/`, and more that name `vtr::alloc`, `vtr::io`, `vtr::exec` or `vtr::net`.
  Branches in flight (phases 10 to 13b) would each conflict with the rename.
- **Keep the names and put the mapping where readers look** (chosen). A table of
  directory, target, include path and namespace in `libraries/README.md`, the file a
  reader opens to find a library, for every component whose three names do not follow
  the rule; `tools/check.py list` stays the lookup for the rest.
- **Keep the names without a table** (decision 0035 alone): costs nothing, but leaves the
  review's finding open.

## Decision
Keep every current directory, target, include path and namespace. `libraries/README.md`
gains a "Names that differ" table listing each component whose include path or namespace
is not `vtr/<name>/` and `vtr::<name>` (with `-` as `_`), including the `hal/linux`
backends and the plain-`vtr` namespaces. Decision 0035's rule for new components stands:
the target, include directory and namespace match, except a backend implementing a
portable interface, which takes the interface's. A new mismatch is added to the table in
the same commit.

## Consequences
No churn for consumers, the published packages or the branches in flight. The table can
go stale: it is checked by eye when a component is added, as the `libraries/README.md`
area table already is. Revisit, as decision 0035 says, before any of these libraries
reaches 1.0, when renaming costs less than it will after.

## Evidence
- `git grep -l -E '<vtr/(io|exec|sim|net)/'` on 2026-12-11: 172 files.
- The component scan behind the table (each component's `include/vtr/*` directories and
  the most common `namespace vtr::...` in its headers), 2026-12-11.
- `plan/reviews/2026-12-11-navigability.md`, finding 6.
