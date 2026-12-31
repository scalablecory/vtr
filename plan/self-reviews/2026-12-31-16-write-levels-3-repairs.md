# Self-review: the repairs after 0293's step 3, and eight streams counted

1. **Header.** 2026-12-31, phase 16, decision 0293: the second reader's findings 1 to 6 on
   step 3, the missing tests, the owner's HTTP/2 test and the P50 table. Branch at
   `f9a75f20a`, merged by the lead as `f29647c15`, with no conflict and no repair (round
   t332: windows-clang, linux-clang, three images, the page's sizes, deps).

2. **Process.** What I would do otherwise:
   - **Read the record before the design that builds on it.** I sent the lead a design of
     step 4 in which `more` waits for a full packet, and 0293's items 12 and 13 forbid
     just that. The lead accepted it with conditions; I found the contradiction only when
     I looked up "dry" for HTTP/1.1. Two rounds of messages went to a design that the
     record had already turned down in its table of rejected definitions.
   - **Ask what a coroutine handle belongs to before keeping it.** `delivery.hpp` resumed
     the frame of the detached starter in place of the coroutine that stood still inside,
     which destroyed it. The first test of the case found it in its first run. A table of
     who holds which handle, before the code, would have cost less than the debugger.
   - **Check a number before it is sent.** The design said "about 790 bytes" for a
     segment that I had not worked out; a correction followed minutes later.

3. **Inefficiency.**
   - The lanes test failed 40 times of 40 for two reasons of its own: it counted the FIN
     of the line before as a second segment, and the simulated host works only when core 0
     looks. I looked for a fault in the bell first. The model's header doesn't say that
     what another core sent lies still until core 0 wakes, up to 250 ms.
   - Four commits were written with four message files made at once: the tool refuses a
     message older than the commit before it, so three had to be given again.
   - linux-asan built for the longest time of all, and no source could change meanwhile.
     I read the code of the next step then, which was worth it.

4. **Rework.**
   - A case count in netstack's `tests/README.md` was stale while the one in its README
     was right: two places hold the same count, and `precheck` found it only after the
     commit.
   - Commit `c41567320` says that a tail which a refusing card kept back is sent before
     the reset. It is not: such a close sends nothing, as the README and the test say. I
     wrote the message from the finding and not from the test's name.
   - The first version of the reset test had large windows, and the congestion window
     delayed the first DATA: 240 ms, where the exact answer is 80.
   - 22 mutation entries had to be quoted anew, since the repairs rewrote their lines.

5. **The work product.** The event log now has three states for one coroutine (none,
   standing still, waiting for the connection) in two handles and a pointer. It is right
   and tested, and it is the part that I would least like to change again: whoever adds a
   fourth state should write the table first. The table of the eight streams holds today's
   numbers by hand, ten rows of ten; a step that changes them edits all of them, which is
   the intent.

6. **Scripts and tools.**
   - `tools/probe.py --like TARGET --at DIR` refuses when a header changes that the
     target's linked objects read, which is right, but it leaves no quick way to count a
     prototype of a header change. A mode that builds the objects anew in a folder of its
     own would have saved an edit in the tree.
   - `tools/hooks/no_shell_edits.py` says that `build/` is free, and refuses inline Python
     that writes there. Either its text or its check is wrong.
   - `commit_checks.py` could take several messages with their paths in one call.

7. **Instructions.** "Keep the brief" worked: after a summary the file had the order of
   the work and the open questions. It lacks one sentence: a design that is sent to the
   lead cites the items of its record that it touches, by number.

8. **Recommendations.**
   - Agent: a design for a step of a record lists the record's items that it rests on or
     changes, each with a line. (`.claude/agents/vtr-worker.md`)
   - Agent: a commit message that says what a repair does is held against the names of its
     tests.
   - Code: `hal/hyperv-board`'s testing board says at its top that the simulated host
     works only when core 0 looks, or does it on every core's look.
   - Tool: the hook's text or its check for Python that writes under `build/`.
   - Tool: `probe.py --at` with objects of its own.
