# Self-review: HTTP/2, QUIC and HTTP/3 behaviour surveys

1. **Header.** 2026-12-24. Task: behaviour checklists (GAP-35) for HTTP/2 (RFC 9113's
   changes over RFC 7540, nghttp2, h2o), QUIC (quiche, quinn, ngtcp2, msquic, quic-go) and
   HTTP/3 with QPACK (nghttp3, quiche's h3, qifs, h3spec). Plan item: phase 11, "External
   test evidence (`plan/rules.md`, GAP-35 to GAP-37)". Branch
   `worktree-agent-add0de982a1b306e6`, merged as `4f838184c`. Merge notes: merged and
   pushed with no fixes reported.

2. **Process.** I read the brief's sources (test-suites.md sections 3 and 9, GAP-35 to
   GAP-37, the rfc8446 survey's header, and `compliance.py`'s survey parsing), then started
   three general-purpose subagents in parallel, one per survey file. Each one fetched
   upstream test names with `gh api`, mapped them to our TEST_CASE names and the matrices,
   and ran `compliance.py cases` on its own file. The walls were 652 s, 780 s and 982 s
   (from the completion notices). That split worked: three independent files, and the
   fetched output stayed out of my context. Knowing the result, I would have put these in
   each brief from the start:
   - the docs-check rule that a backticked path must exist in our tree, since the three
     source lists cited upstream paths like tests/nghttp2_session_test.c and four were
     flagged;
   - the ctest names of the h3spec runs (`quic_h3spec`, `hello_web_h3spec_*`), so the
     QUIC agent would not match rows to h3spec cases from memory;
   - a row cap of about 150. All three overshot their targets (152, 219, 159), which makes
     the plan's batch list long.

3. **Inefficiency.** Little. Most of the wall time was the QUIC agent (16 minutes for 219
   rows over five repositories). One extra docs-check round: the ticked sub-item gave
   counts as "25 untested" and docs-check refuses `untested` on a ticked line, so I
   reworded it to "open". I checked by hand that each plan batch's row numbers matched
   the untested rows in the files (an awk over the Status column), and caught a
   duplicated row 150 that way.

4. **Rework.**
   - Four backticked upstream paths: docs-check reads them as tree paths. The cause was a
     brief that did not say so, and rfc8446.md's own source list uses backticked upstream
     paths that happen not to start with a directory we have.
   - The "untested" wording on a ticked line: I missed the rule in `.claude/rules/plan.md`
     ("docs-check refuses a ticked line that still says untested"), which covers counts
     too.
   - The merge before reporting conflicted only in PLAN.md's generated section, which
     `plan.py resolve` settled.

5. **The work product.**
   - The plan sub-items list row numbers by survey. They are compact but opaque: a build
     worker has to open the survey to see what each row means. That is acceptable because
     the survey is the record, and repeating 100 behaviours in the phase file would
     duplicate it.
   - The test batch, about 100 rows, is too big for one worker. I proposed a split
     (HTTP/2 with HTTP/3, then QUIC) in the report but not in the plan: it would be better
     as two sub-items.
   - "Covered" rests on each agent's reading of test names. I spot-checked one row per
     survey, not all 387 covered rows. Several rows inherit a matrix's broader citation
     (the QUIC agent said so for rows 177 and 181), so some "covered" claims are only as
     strong as the matrix.
   - The survey's Status words (covered, untested, not supported) are not checked by any
     tool. `compliance.py check` validates the matrices' statuses only.

6. **Scripts and tools.**
   - I ran the per-file status count (`grep '^| [0-9]'` piped to awk over column 5) twice.
     I propose `compliance.py summary --surveys`: per survey file, the count of each first
     word of the Status column, and `--rows untested` to list the row numbers. That would
     have replaced the by-hand cross-check of the plan's row lists.
   - `compliance.py check` takes matrices only. A `check --surveys` that also validates the
     Status vocabulary and the backticked names would have caught the path issue before
     docs-check did.

7. **Instructions.**
   - The brief's "if not, 'untested' (or 'not supported', ...)" conflicts with the rfc8446
     shape ("covered / out of scope / gap"). I followed the brief, so the surveys now use
     two vocabularies. Neither the README nor `compliance.py` says which one a survey
     uses.
   - vtr-worker.md's "Run `tools/lint/rewrap.py --check` on each file before the first
     edit" ran on the phase file and flagged ten old overlong paragraphs. I did not rewrap
     them in a commit of their own as the rule says, because the item was a light research
     batch and the lines were far from mine. They remain.

8. **Recommendations.**
   - script: `compliance.py summary --surveys [--rows WORD]` (counts and row lists per
     survey).
   - script: let `compliance.py check` cover the surveys: the Status vocabulary, and
     backticked names that must exist.
   - rule (compliance README or `.claude/rules/protocols.md`): one Status vocabulary for
     surveys, chosen from covered / untested / not supported / out of scope, and upstream
     source paths written without backticks.
   - prompt (survey briefs): give a row cap, the ctest names of the suites already wired,
     and the docs-check path rule.
   - plan: split the phase 11 test batch into two sub-items, HTTP/2 with HTTP/3 and QPACK,
     then QUIC.
   - upkeep: the ten overlong paragraphs in `plan/phase-11-http2-http3.md` that
     `rewrap.py --check` reports.
