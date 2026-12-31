# Self-review: rooms and slices (decision 0294, its later versions)

1. **Header.** 2026-12-31, phase 16, decision 0294, text only, branch
   `worktree-agent-af94f42031dee2048`. It covers what came after
   [the first version](2026-12-31-16-a-stream-lends.md): d6db0a7b6 (a room awaited, placed
   when it is taken), aacf30e1b (the owner's sketch: placed when it is written), and the
   version after its second reader ("the shape itself is right", eight faults). Written
   before the merge, as the lead asked.

2. **Process.** What I would do otherwise:
   - **Ask for the shape in the owner's own code first.** Three versions guessed at it.
     The fourth was four lines from the owner, and it took away two open questions that I
     had listed as "not known". A question "how would you write it?" after the fifth
     sentence would have cost one message.
   - **Write the owner's lines wrongly before writing about them.** The worker's file asks
     for ten wrong ways to write each call. I listed ways that my model already answered.
     The most natural loop, without `consume`, corrupted only with a slow peer, and was
     not in the table.
   - **Do the sum of a bound with the smallest input.** "16 KiB on their way" with the
     sketch's own 12 bytes is 1,366 buffers. One division would have shown it.

3. **Inefficiency.**
   - Probes at `nice` 19 beside another worker's build ran into their time limits three
     times. `nice` 10 and a job in the background ended that.
   - The record was cut to 380 lines four times. Half of it was about copies, which the
     shape doesn't need. Moved out, the rest is 300 lines with more said.

4. **Rework.**
   - **An awaited `send_room` whose refusal ends as a whole, shorter answer.** The model
     had a check that a refusal does *not* fail the response. I had tested my choice and
     not asked what the client sees.
   - **A second writer on HTTP/1.1's stream.** I found that nobody sends there, and named
     a pass, without listing who else writes to that stream. It is the mistake of the
     first version (TLS's queue and the reading side) again, one layer up.
   - A test of mine started two senders at once; the model of TLS had one place for a
     waiter. It looked like a fault of the shape for ten minutes. An assertion there, as
     our TCP has, would have named it.
   - The first random test had no wait in it at all. A count printed beside "so it is"
     showed that; since then each run prints how often the interesting thing happened.

5. **The work product.** The first step is now what a person can judge: one version of
   HTTP, three handlers. The steps for the copies stand alone, with the hit rate that
   decides the dearest one. I would still watch the four stretches of a room: a rule that
   a reader can't see in their own code. It is loud, but it is a surprise.

6. **Scripts and tools.**
   - A false report: GCC 14 with `-fsanitize=address,undefined` says "store to null
     pointer" at `async_frame.hpp:175` and `:178`. The address is made by `lea`, which
     sets no flags, and the `je` after it reads those of the shadow check in front. The
     store is made. It needs both sanitizers together and a coroutine with other code in
     it (a JSON writer); four smaller programs didn't show it. `linux-asan` is Clang,
     which doesn't. I had left it as "not looked into" in two reports.
   - `probe.py --cxx gcc --flags=-fsanitize=...` could name this on its `[ok]` line.

7. **Instructions.** "A design for a user who is no expert has a page, for each public
   call, before the first line of code" is right, and I read `send_room` as an inner call.
   It is what every handler will call.

8. **Recommendations.**
   - agent: a limit is worked out with the smallest thing that a program can ask for, too.
   - agent: a proposal that adds a writer to a stream lists all who write to it today.
   - prompt: when the owner describes a shape in words, ask for their few lines of code
     before the second version.
