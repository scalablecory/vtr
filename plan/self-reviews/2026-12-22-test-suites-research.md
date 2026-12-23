# Self-review: the standard test suites research

1. **Header.** 2026-12-22. Task: a documents-only research batch, the catalog of
   conformance, interop and torture suites for every protocol and format
   (`research/protocols/test-suites.md`), with plan sub-items in the external-evidence
   items. Branch `worktree-agent-a60aaf7392004420c`, commit 4e9ba3f31, merged to main as
   6150f51fd. Lead's notes: the intent review found it serves, with no findings; the lead
   reworded section 9 so the adopt list is an order, not M5 scope, and fixed decision
   0089's tlsfuzzer licence (GPL-2.0, not LGPL-2.1).

2. **Process.** The order worked: grep the tree for what is wired first (CMake files,
   then the scripts they run), then the GitHub API for licences and dates in one batch,
   then the web only for what has no repository (TAHI, Apple's BCT, ISC's tester). With
   the final document in view, I would have:
   - read `merge-worker`'s line on anchors before the plan edits, not after. "Anchor it"
     in the brief turned out to mean a distinctive quoted first line, and I spent two
     greps finding that out;
   - written section 9 as an order of adoption from the start. The brief asked for "the
     adopt list in priority order for M5", and I wrote it as though it were M5 scope.
     The lead had to reword it. Choosing which suites belong to M5 is the owner's scope
     call, so the document should only give the order;
   - checked each "wired" claim's test name with `tools/check.py list` while writing the
     row, not afterwards. Four rows named tests that don't exist (`crypto_ecdsa_test`
     where the tests are `_1` to `_6`, `http_parser_fuzz` for the client's parser,
     `hello_web_linux` as a DNS peer test), and each needed a separate Edit.

3. **Inefficiency.**
   - One inline Python batch of ten replacements was refused by the shell-edit hook.
     Redoing it as ten Edit calls cost a turn. The rule was in CLAUDE.md; I wrote the
     script out of habit.
   - The `gh api repos/...` loop guessed many repository names wrong: cweb/uri-test-suite,
     tahi-ipv6, Canop/silesia, ednscomp, cloudflare/tls-interop-runner and others gave
     404s. A search first (`gh search repos NAME`) would have found the real names in one
     call each.
   - `gh api repos/pendulum-project/ntpd-rs` returned trifectatechfoundation/statime, a
     redirect I couldn't explain, so ntpd-rs's maintenance year is unpinned.
   - Web searches for TAHI and BCT returned mostly old mirrors and forum threads. Three
     searches and three fetches established little beyond "distributed on request" and
     "needs a Mac".

4. **Rework.**
   - Section 9's framing, reworded by the lead (cause: I read "priority order for M5" as
     scope).
   - Four wrong test names in the "wired" column (cause: written from memory of the
     grep, not from `check.py list`).
   - Four prose lines past 90 columns, refilled with `rewrap.py` (cause: no wrap check
     while writing).
   - Decision 0089's licence error was found but not fixed. That was correct under the
     brief; the lead fixed it.

5. **The work product.**
   - The per-protocol tables are wide: seven columns, with a verdict cell that carries
     its reason. They read well in a renderer and poorly in a terminal.
   - A machine-readable form would let `ci.sh` or `plan.py` show which adopt suites are
     still unwired, and keep the "Here" column from going stale as tests land. That form
     is a JSON file beside the document with one record per suite: name, URL, licence,
     protocols, role, status and ctest name. It is worth doing only once a second
     consumer exists.
   - The "Here" column will go stale the moment someone wires a suite. No check ties it
     to the ctest names. `compliance.py cases` checks matrix rows the same way and could
     be extended to this file's backticked test names.
   - Section 7 (drivers) is thin, and honest that little exists. Section 6 (planned
     protocols) is one table with eight columns, which is hard to read. Splitting it by
     phase would help when those phases start, not now.

6. **Scripts and tools.**
   - **A repository-facts tool** would have saved the 404 retries, done by hand twice:
     `tools/research/repo_facts.py OWNER/NAME...` (or a URL list). For each repository it
     prints one line: canonical name after redirects, SPDX licence (falling back to the
     first line of the LICENSE file when the API says NOASSERTION), last release tag and
     date, last commit date, and archived. It should handle GitHub, GitLab and Codeberg.
   - **A test-name check** for research documents would have caught the four wrong names
     before commit: `compliance.py cases` (or docs_check) extended to verify that a
     backticked word ending `_test`, `_interop` or `_replay` is a ctest name.
   - **A wiring inventory** I assembled by hand from five greps:
     `tools/check.py list --peers`, listing each `add_test` whose script names an
     external tool (h2spec, tlsfuzzer, chrony and so on), with the tool's name, read from
     the scripts' docstrings or a label.

7. **Instructions.**
   - The brief said "Prefer primary sources", which was right, but gave no fallback for
     suites without a repository. BCT's download is behind an Apple developer login and
     TAHI's site has lapsed. A line saying "where the primary source is unreachable,
     record why and what was read instead" would have saved deliberation.
   - "Anchor it" for a new plan item was ambiguous: it could mean an HTML anchor or a
     quoted first line. The meaning is in `merge-worker` (line 160), which a worker
     doesn't read.
   - The brief listed phases 11, 11e, 12c, 12d and 13 as the ones with an
     external-evidence item. That was accurate, but 11d and 13c, which needed new items,
     were left for me to find. Naming them would have been quicker.
   - "the adopt list in priority order for M5" invited the scope reading the lead then
     corrected. "In priority order (an order, not M5 scope)" says it.

8. **Recommendations.**
   - script: `tools/research/repo_facts.py` as in 6, for every research batch that cites
     projects.
   - script: a ctest-name check over backticked test names in `research/` documents (an
     extension of `compliance.py cases` or docs_check).
   - prompt: research briefs say what to do when a primary source is unreachable, and say
     that a priority list is an order, not scope.
   - agent: `vtr-worker.md` defines a plan "anchor" as the item's quoted first line, as
     `merge-worker` does.
   - plan: the adopt list's open suites (h3spec, Http11Probe, packetdrill, the IPv6 Ready
     specifications, the QUIC Interop Runner, TLS-Anvil, BCT) are now sub-items. When one
     is wired, update the document's "Here" column in the same commit.
