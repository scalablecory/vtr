# Self-review: the root README (12q)

1. **Header.** 2026-12-26, phase 12q, the item "The root README is the project's front
   door". Branch commits 6e030be70 and 7e591a2e1. The lead merged it with one change: the
   license sentence in "Use one library", which now also says what the section is for.
2. **Process.** The commands were tried before the text was written, and that found the
   two facts that shaped it: `tools/run.py hello-web` fails on port 443 on its default
   host, and CMake 3.28.3 does not configure the tree. The outline went to the lead after
   the text existed; it would have cost less before the tools were changed.
3. **Inefficiency.** `ci.sh deps` (171 s) and `merge.py check` ran one after the other and
   check much of the same. `check.py list --tests` in a chain of greps sent the whole
   chain to the background.
4. **Rework.**
   - The program of the consumer project was first called `hello`, a name on which
     `tests/consumer/run.py` decides to copy a file. It became `settings`.
   - The mutant "sync of one guide rewrites the root README too" survived: the test named
     a component without a guide, so `sync` ended before the line. A look at the status
     that the call returned would have shown it when the test was written.
   - Two older mutation entries went stale, one because its line now occurs twice.
   - The link to `libraries/README.md`, which the brief asks for, was missing until the
     brief was read again before the report: a second commit, after `ci.sh deps`.
   - "This is no permission to do it" was a sentence for a lawyer, not for the reader.
5. **The work product.** 163 lines, where 197 were too many: a third is the first program
   with its commands and output. That part earns its place because a test holds it. The
   tool that measures the showcase is still called `readme_image.py` (K9 in
   `plan/tools.md`), and now it reads no README at all.
6. **Scripts and tools.** The commands in the README's `sh` blocks are held by nothing:
   `usage.py` lets them stand without a file. A test could at least check that each script
   and each preset, host and test name in them exists.
7. **Instructions.** CLAUDE.md's "presets in `README.md`" was wrong after this work; the
   lead has it. The worker file's "add each later message" to `build/brief.md` was not
   followed for the lead's three remarks.
8. **Recommendations.**
   - script: check the names in the root README's `sh` blocks (item 6).
   - prompt: for a text, ask for the outline before the tools that follow the text change.
   - agent: before the last commit, not before the report, read the brief again.
   - code: the lowest CMake that configures the tree, found and written where 3.28 stands.
