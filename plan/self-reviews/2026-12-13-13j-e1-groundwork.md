# Self-review: phase 13j, E1 groundwork (exceptions API conventions)

## 1. Header
- **Date:** 2026-12-13.
- **Task:** research ahead of E1. Survey every component's error sites under decision 4, draft the API conventions, the contract-suite changes, the rule edits and the risks. No builds.
- **Plan item:** `plan/phase-13j-exceptions.md` E1 (groundwork only; nothing ticked).
- **Branch:** `worktree-agent-af8b39c66cfa793ae`, commit `d0bddea4`. The lead fast-forwarded main onto it; the lead's follow-up is `6249f30d`.
- **Lead's merge notes:** no conflicts, and docs_check passed. The lead settled R1, R3, R10 and REQ-S5 in the phase file, and folded R4, R6, R7, R8 and R16 into E4, E7 and E9.

## 2. Process
- **Order of work:** I read the phase file, decision 0004 and the two research notes first, then counted error sites with a scratch script, then read the APIs for the three worked examples, then the contract suites, then the rule text.
- **What I would change:** read `tools/check-release/readme_checks.py` and `.claude/rules/readme.md` before drafting the README conventions. I first drafted a renamed "Ownership, cancellation, errors" heading. Only when the readme rule loaded (on reading `research/README.md`) did I learn the heading is checked data in `HEADINGS` and present in every README. Rewriting it as a `### Errors` subsection cost three edits. More generally: before drafting a rule change, grep `tools/` for the literal text being changed. Checked data beats rule text, so a tool may enforce the very string I am about to edit.
- **When I checked:** I verified the cited API names (`allocate` vs `try_allocate`, `pause_until`'s signature, the lease destructor) after writing the draft, not before. That caught one wrong name, `try_allocate`, in three places. Checking names while drafting the examples would have avoided the rework.

## 3. Inefficiency
- **The deps check:** `tools/ci.sh deps` took 211 s for a change that touched no code or CMake. I then spent three tool calls waiting on it: one blocked `sleep`, and an `until`-loop that itself moved to the background. Running it with `run_in_background` from the start and acting on the notice would have cost one call. For a text-only research note, `ci.sh deps` bought nothing. The checks that mattered were the link check and docs_check, and docs_check runs at the lead's merge.
- **Survey scripting:** `tools/check.py list` printed 42 components and stopped short, so I wrote a `CMakeLists.txt` walk instead. I ran the counting script about five times, with grep follow-ups for error types the enum regex missed (`tls::result` over `alert`, `io::result` users, `noexcept` per component, layer sums in awk). Each was a hand-filtered one-off that a single script with layer grouping would have answered.
- **Hand arithmetic:** I summed the per-row `noexcept` figures in my head and got three rows wrong (342, 613 and 676 instead of 272, 363 and 492). The edits after the cross-check were rework that a script printing the table rows directly would have prevented.

## 4. Rework
- **The README heading convention** (above). Cause: a rule not read until late. It lives in `.claude/rules/readme.md`, which loads only when a README is read, and the research task never opened a component README.
- **`try_allocate`, a name that does not exist.** Cause: I wrote from memory of the convention ("try_ forms") instead of opening `allocators/provider.hpp` first. This broke CLAUDE.md's "Read before calling", applied to prose.
- **Three wrong `noexcept` sums and a risk cross-reference (R12 for R10).** Cause: manual aggregation, and a renumbered risk list.
- **The lead's fixes after merge:** none to the note. The lead moved the decisions into the plan, which is the intended use.

## 5. The work product
- **Call depths are estimates.** I read them from the code structure of the libraries I opened (fat, tls, http, hpack) and inferred the rest from API shape. Two cheap checks would have measured them:
  - **Statically:** for each `std::unexpected` origin, walk callers in clangd's call hierarchy (`clangd-20` via the LSP tool or `--check`), up to the first frame that inspects `.error()` rather than forwarding it. Forwarding frames are exactly the `PROP` regex lines, so the walk can stop at a non-propagating caller. That is a per-component script over `compile_commands.json` in linux-clang.
  - **Dynamically, cheaper still:** in each component's existing error-path tests, compare the stack depth at the origin with the depth at the test's check. A `__builtin_frame_address` counter would do; for coroutines, count `await_resume` calls between the origin and the test's frame. The tests already exist (the mutation specs prove the error paths), so this is one instrumented run per component.

  Either would turn a "2s to 3s" column into measured numbers, which matter for decision 5's cost (one rethrow per coroutine frame).
- **The survey script's home.** It belongs in `tools/`, as something like `tools/errors/error_sites.py`, re-run at each E9 sub-item as the progress count. It needs three changes:
  - layer grouping built in, matching E9's sub-items;
  - a `noexcept` column;
  - once R2's rename lands, a count of the remaining `io::result`/`std::unexpected` sites per component, giving E9 a monotone "sites left" figure.

  Kept under `research/` it reproduces the note; in `tools/` it would be a ratchet input like `source_lint.py`'s backlog. Worth moving at E9's start, not before: the regexes should be fixed against the final hierarchy (`vtr::raise<` as the throw origin).
- **Hierarchy and conventions.** Eight kinds may be one or two too many: `authentication_failure` and `out_of_space` have few origins outside x509 and storage. E1 should keep them only if a handler is known to catch them distinctly (the TLS alert mapping does for authentication).
- **The worked examples** were written against the current headers. One is not yet probed: the TLS `handshake` returning `task<bool>` for cancellation. A `tools/probe.py` compile of the converted `fat` signatures against `coro/task.hpp` would have checked that `task<std::pair<std::size_t, vtr::lease>>` and `task<std::optional<...>>` are well formed. They are today's types, so the risk is low.

## 6. Scripts and tools
- **`tools/errors/error_sites.py`** (proposed; described in section 5):
  - **Inputs:** root, optional `--layer`, optional `--component`.
  - **Output:** one line per component, or one per layer with `--by-layer`: results, origins, propagation, panics, `noexcept`, enums. The default output should stay under 100 lines.
  - **Saves:** the five reruns and the awk sums of this session, and every E9 sub-item's sizing.
- **`check.py list` with no word** printed only 42 of 99 components. A `--all` mode, or a count line, would have told me the list was partial instead of my finding out by comparing with `ls`.
- **`ci.sh deps`** has no fast path for a change with no code or CMake: 211 s for a Markdown and a Python file. A `ci.sh deps --if-needed`, skipping when `git diff --name-only main` has no `.cpp`, `.hpp` or `CMakeLists.txt`, would have returned at once.

## 7. Instructions
- **The agent file** says: "Before you report, merge main into your branch. Then ... `tools/ci.sh deps`". Under the text-only bullet it also says "An item that changes only documents ... builds nothing". The two conflict for a research note. `deps` configures a preset, which is a build in all but name. The text-only paragraph should say whether `ci.sh deps` applies, and I think it should not when no code, header or CMake file changed.
- **The prompt asked for call depths** without saying whether estimates were acceptable. I estimated and said so. A line such as "estimate, or measure with X" would have settled it up front.
- **The prompt names the rule edits of decision 7.** The readme heading checked in `readme_checks.py` is not among them, and neither are REQ-S5, `ARCHITECTURE.md` or decision 0011. Decision 7's list was incomplete; the note records the extra places, and the lead has REQ-S5 in hand now.

## 8. Recommendations
- **script:** move `research/exceptions-api-conventions/survey.py` to `tools/errors/error_sites.py` at E9's start, with layer grouping, a `noexcept` column and `vtr::raise<` origins; use it as E9's progress count.
- **script:** measure the call depths in E9 rather than estimate them: one instrumented run of each component's error-path tests, or a clangd call-hierarchy walk from each origin.
- **agent:** the text-only paragraph in `.claude/agents/vtr-worker.md` should say `ci.sh deps` is skipped when no code, header or CMake file changed.
- **script:** give `ci.sh deps` a mode that skips when the diff has no code or CMake.
- **rule:** before drafting a change to a rule or convention, grep `tools/` for the literal text: checked data overrides the prose (CLAUDE.md's precedence list). Add this to the upkeep or new-library skill text for convention changes.
- **tool:** make `check.py list` with no argument say how many components it printed of how many exist, or list them all.
- **prompt:** a research brief asking for per-site measurements should say whether estimates are acceptable and name the cheap measurement if not.
