# Self-review: a stream lends its room (decision 0294)

1. **Header.** 2026-12-31, phase 16, "Writes in the largest packets, and in batches"
   (`plan/adhoc/phase-16-details.md`), decision 0294, text only, branch
   `worktree-agent-af94f42031dee2048`. First version `706b4aaec`; a fresh reader found it
   "sound after named repairs; not as written", and the repairs are the next commit. This
   is written before the merge, as the lead asked.

2. **Process.** What I would do otherwise:
   - **A table of waits before the API.** The worst fault was a `room_for` that could wait
     for ever: at the ring's end, and behind the writer's own promise. The worker's file
     asks for such a table ("who waits, for whom, how long at most") for a program that
     asks another core or process. I didn't take a stream's two halves for one. Three rows
     (ring's end, held tail, dry pool) would have shown all three faults.
   - **List who else writes to the thing that is lent.** TLS's queue also gets records
     from the reading side. I had read `advance()` for the table of copies, and asked of
     it only where bytes are copied.
   - **The mark after the baseline.** I wrote 3 % with no number for a whole answer,
     beside two runs of my own that differ by up to 11 %.
   - **What went well:** counting the copies from the code first. No row of that table was
     found wrong, and it showed that TLS's own copies need no new concept.

3. **Inefficiency.**
   - The two probes configured linux-gcc (65 s) and linux-clang (12 s) in a worktree that
     builds nothing else.
   - Both cycle programs ran beside two other workers' builds, load 10 to 14. Some rows
     were ten times too high, so each number carries a warning and none can set a mark.
   - The first version was cut from 337 lines towards 300 by a script that I then didn't
     use: I made the same cuts again as Edits.

4. **Rework.**
   - **I cut the only sentence on the ring's end.** My notes had the wrap as an open
     question with two answers. The first version kept one line of it, under
     "Consequences", and that was wrong (it spoke of one record more, not of a wait). I
     deleted it to save a line. Cause: I shortened by how a line reads, and not by what it
     carries.
   - A last reading before the commit found that a longest record doesn't fit our ring,
     which made the first step's own judge impossible. I repaired the sentences and didn't
     ask what else rests on the ring's size and shape. The wrap was the next question.
   - "Kestrel doesn't give a handler the connection's memory" was read for HTTP/2 and
     written for both versions, though I had fetched the HTTP/1.1 source.
   - `give` ran once with one room, and the example gave it a JSON writer whose size
     nobody knows. The brief named that writer as a user. I compiled the shape of TLS over
     TCP, and no writer.

5. **The work product.** The core has held: a loan for the length of a call. It is now
   less: a handler has no `fill`. The order has turned round, and that is the larger gain:
   the two steps before lending need no concept, and may leave little for it. The record
   is long for a proposal; if steps 1 and 2 win most of it, its TLS rules are never
   needed. They could have waited for step 0, but the reader showed that without them the
   cost of lending was told too low.

6. **Scripts and tools.** `tools/probe.py` did what I needed. Two cycle programs had the
   same loop (time-stamp counter, least and middle of many runs, ways by turns). A header
   for probes with that loop, which also prints the load, would have saved the second.
   That is a wish and no request: two uses are few.

7. **Instructions.**
   - "Keep the record readable: at most about 300 lines" and the list of what the brief
     wants answered pull against each other. I met the first by shortening what I knew
     least about. A line that says "what is cut goes on the list of what isn't known"
     would help.
   - The worker's file has the table of waits under "a program or library that asks
     another core, process or server". A call that waits for its own stream's other half
     needs it as much.

8. **Recommendations.**
   - agent: extend the line on the table of waits to every call that waits for room,
     memory or an acknowledgment, and ask for it before a proposal is committed.
   - agent: a proposal that is shortened keeps each open question as a row under "What is
     not known"; no question goes with its sentence.
   - prompt: a design brief names each kind of user, and asks for a compiled example of
     each. The one that I didn't compile was the one that failed.
