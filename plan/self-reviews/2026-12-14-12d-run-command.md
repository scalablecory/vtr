# Self-review: 12d run command (tools/run.py, qemu_run.py serve mode)

## Header

- Date: 2026-12-14.
- Task: the `web` item's sub-item "a run command, tools/run.py, and a serve mode in `qemu_run.py`" (`plan/phase-12d-application-libraries.md`).
- Branch: `worktree-agent-a2dcc2092903fb1df`, final commit 7d371b0c.
- Merge: fast-forward onto main.
- Lead's notes: docs_check, source_lint and `ci.sh deps` pass after the merge, and no stray QEMU was left. No fixes were needed.

## Process

- Order: read the files, built one image, booted it by hand with slirp, then wrote the code, then the ctest, then the unit tests and the mutations. It worked.
- The hand boot (`hostfwd` plus curl, under a minute) answered the slirp/DHCP question before any code existed. I would do that first again.
- What I would change: run the full `tools/tests` discover right after writing `test_run.py`, not only the file alone. See Rework.

## Inefficiency

- Little time was lost. The two builds were ccache-warm: `web_app_uefi` took 16 s and `web_app_linux` 6 s.
- The full mutation spec took a few minutes, because its five ctest-oracle entries boot KVM about 15 s each. I ran it twice, once more after the last edit.
- The `no_shell_edits` hook refused two commands:
  - a redirect into `$S/serve.txt`, because the hook cannot resolve the variable (a literal path works);
  - an inline Python that wrote a scratch JSON (the Write tool works).

## Rework

- **Module name clash.** `test_run.py` did `import run`. In `unittest discover -s tools/tests`, another test has already imported `tools/ci/run.py` as `run`, so 16 tests failed in `ci.sh deps` but passed when run alone. The fix loads `tools/run.py` by path as `vtr_run_tool`. Cause: I ran the file alone, not the discover. No check names the clash ahead of time.
- **Ready race in the ctest.** The first `run_serve.py` fetched / itself and beat qemu_run's once-a-second probe, so the ready-line check failed. The fix waits for the ready line, then fetches once.
- **Leaked guests.** The death-signal mutations left two KVM guests running. In a failing run nothing reaps a guest whose runner was SIGKILLed. I added `kill_guests(port)` (a scan of `/proc/*/cmdline` for the unique `hostfwd` port) to every exit path of `run_serve.py`.

## The work product

- **Data-driven table.** `run_apps.json` keeps run.py generic. Its placeholders are `{port}`, `{interface}` and `{free_port}`, and `test_run.py` checks that no others appear.
- **Artifact lookup.** It is an `rglob` of the entry's `file` under the build dir, refusing none or several. It is cheap (0.08 s on kvm-x86_64), but it depends on the file name being unique in the tree.
- **Notes for the hello-web worker:**
  - Add one entry, keyed by the app's name. Per host it needs `target` (the CMake target `check.py build` builds) and `file` (the artifact's basename: the binary on Linux, `<target>.img` for UEFI). Set `guest_port` if the app does not serve on 80.
  - A Linux `args` list must give a port that needs no privilege, through `{port}`. Every other listening port goes through `{free_port}`. web-app's Linux build binds discard 9 and chargen 19 by default and fails unprivileged.
  - Under slirp the image gets 10.0.2.15, with router 10.0.2.2 and DNS 10.0.2.3 from slirp's DHCP. An upstream fetch by name then uses slirp's DNS, which forwards to the host's resolver. The fetch is untested through slirp.
  - Serve mode's ready probe is a GET / that accepts any status. An app with no route at / still counts as ready on its 404.
  - To boot it in ctest, copy `run_serve_uefi` (`examples/web-app/CMakeLists.txt`). Pass `tools/tests/run_serve.py` the app and expected body: today it hard-codes `web-app` and `Hello from vtr!`. Adding `--app`/`--expect` arguments is about five lines.
- **`own_group`.** Both the parent-death signal and the separate process group sit behind it. Only the killed-runner step proves them. The "Ctrl-C reaches qemu_run alone" half has no test that tells it apart, as the spec entry says.

## Scripts and tools

- `run_serve.py` is shaped for one app. As said above, `--app`/`--expect` would let hello-web reuse it instead of copying it.
- The ctest mutation oracle was `tools/check.py test -p kvm-x86_64 run_serve_uefi`. A spec entry could equally use `"test"` with `"preset"`. Both work; neither is documented as preferred for script tests.
- No tool misled me. `mutate.py --spec` with a scratch two-entry spec was the fast way to rerun the two slow entries.

## Instructions

- The brief said "unit tests in tools/tests/". It did not say that `ci.sh deps` discovers them all in one process, where module names collide. The `.claude/rules/` file for tools does not say it either. One line would help: "a tools test imports a tool by path when its module name is generic".
- The hook's refusal of `$VAR` redirects is correct but costs one retry. The agent file could say "use literal scratch paths in redirects".

## Recommendations

- **rule (tools tests):** import a tool by path when its name could clash in `discover` (`run`, `check`, `main`).
- **script:** give `run_serve.py` `--app` and `--expect`, so each app's serve test is one CMake `add_test`.
- **script:** a shared `kill_guests(marker)` in `qemu_run.py` for every QEMU test that can leave an orphan on failure.
- **agent:** use literal scratch paths, not `$VAR`, in shell redirects (the `no_shell_edits` hook).
