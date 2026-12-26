# Self-review: one call for the end of a program that prints (12m)

1. **Header.** 2026-12-26, "Shared: one call for the end of a program that prints" in
   `plan/phase-12m-apis-from-examples.md`; branch `worktree-agent-ac01638701995fa86`,
   d5985a4ee to a1a3ac5c3. Merged by the lead without a conflict and without a fix. The
   one deviation from the brief, a header without a source file, was accepted.
2. **Process.** The call is ten lines; the work was the 38 examples. I converted all of
   them and then built for the first time. One example first, from the component with the
   fewest dependencies, would have shown at once that `acpi` and `devicetree` do not link
   `core`. A new thing that many are to use is tried first where it is least at home.
3. **Inefficiency.**
   - The first run over four presets bought nothing on three of them: five examples did
     not compile (`vtr/core/output.hpp: No such file`), so no test ran there.
   - `precheck core` came after the examples and not after `core`'s own first version. It
     found the CHANGELOG's hazard line, which one early call would have shown.
   - Main was not ahead when the gates began, and was when they ended. The merge cost
     another `ci.sh deps` (165 s) and three short checks. That is cheaper than
     gating everything again.
4. **Rework.**
   - `core_output_freestanding`, a test that something does not compile, failed on GCC
     alone: `vtr` was not declared at all there, which is another error than the one
     wanted. The test's pattern caught it. A test for a refusal needs the exact message,
     and a control that compiles (`core_output_hosted`).
   - `/dev/full` seemed to do nothing in the first tests of the message: the test harness
     makes stdout line-buffered, so the `printf` failed and not the flush. The child now
     sets its own buffer.
   - I ran `tools/ci.sh` through `python3`, in a script made by copying the line of
     `check.py`. The `SyntaxError` stood in the log; the job's own exit status was 0,
     because the script ends with `git status`. Only the printed `deps 1` told.
   - Two numbers were wrong before they were committed: 11 repointed mutation entries
     where the diff has 10, and what `careless.py` does with the silent examples, which I
     had written from memory. Counting from the diff and the tool's source took seconds
     each.
5. **The work product.**
   - The shape is right: one line, in the place where a reader looks for a status.
   - A cost that I had not seen in the proposal: a person who copies `acpi_machine` now
     links a second library for its last line. The guides say so. Should more libraries
     without `core` get such examples, it is worth asking whether `printf` programs are
     the place for the call.
   - `host`, `dns_banner` and `parse_first` could not be tried by `careless.py`. For the
     first two, nothing has shown the new last line with a lost output. A resolver on
     loopback in a namespace of its own would do it; small, and not done.
   - That an image grows by nothing is argued (no header or library source includes the
     new one), not measured.
6. **Scripts and tools.**
   - `careless.py` prints an example's output as it came: 11 NUL bytes in the log of
     `--all`, so `grep` said only "binary file matches" and showed none of the 19 bad
     lines. It should escape what is not text.
   - The same 19 are bad in each run of `--all`, and I sorted them by hand each time, with
     a scratch script that prints the bad lines alone. Wanted: `--bad` for those lines
     with their command, and a list of known ones, each with its reason, so that the exit
     status speaks of new ones. It would also make the call fit for a gate (N110).
   - G7 has the hazard title that a CHANGELOG line of 90 characters splits. It cost me a
     failed `precheck` too. The way round: the title on a line of its own.
   - N115 (`consumer_every_library` for a new public header) came with my last
     merge of main, and I ran it only because I read what the merge brought.
7. **Instructions.** `.claude/rules/cmake.md` and the worker file say nothing of an
   example that needs a library which its component does not. The answer is one word in
   the example's `DEPS`, and a clause after "Link `vtr::NAME`" in the guide.
8. **Recommendations.**
   - Tool: `careless.py` escapes bytes that are not text; `--bad`; known bad lines with
     reasons.
   - Tool: the hazard title across a line break (G7) before the other parts of G7: it is
     a line of code, and has now cost several workers a run.
   - Agent: a call that many examples are to use is built first in one example of a
     library that depends on nothing.
   - Agent: a script of several checks ends with the worst of their statuses, not with
     its last command's.
   - For the next batch (`drive`, `fat`, `exfat`, `partitions`): look at the examples'
     `DEPS` first; then `fat_card`, `partition_file`, `fat_first` and `exfat_first`, with
     `careless.py --component` before and after. `exfat_first` and `fat_first` are bad on
     a full disk, not on `/dev/full`, so look at which of their files is lost before
     taking the last line for the cure. 12m's open sub-item says of both that their output
     is lost; I took that from the trial's verdict and did not look at the file.
