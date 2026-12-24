# Self-review: `usage-windows`, 12l batch 13b

## 1. Header

- Date: 2026-12-24. Task: usage guides for the Windows components (`iocp`, `rio`,
  `ioring`, `iphelper` and three small ones), phase 12l batch 13b. Branch `usage-windows`,
  handed over at 766f528a0.
- The lead's notes: merged, with conflicts in `PLAN.md` and `plan/tools.md` only. The
  lead asked one question, which section 2 answers.

## 2. Process

- From the first guide (03:54) to the last commit (06:03) took a little over two hours.
  The guides stood by 05:14. The last 50 minutes went into findings that a different
  first hour would have made: `rio`'s first page compared the wrong things.
- **The lead's question: what would have asked "against what would the reader do
  today?"** One line does ask it, and I read it. The skill, section 2: "Run the first
  program on the obvious alternative before you settle on it, and lead with what the
  library wins." I took `iocp` for the obvious alternative of `rio`, because it is the
  component beside it. For the reader, who has neither, it is a blocking `recvfrom` in a
  thread. That is as fast as `rio` one packet at a time, and the page did not say so.
  Four things let it pass:
  - "Obvious" is obvious to the writer. The line does not say whose alternative.
  - Nothing records the answer. `usage.py status` cannot know, and the batch's notes ask
    for corrected claims and for what the newcomer guessed, not for this.
  - The template asks only that the opening say "who should look elsewhere, when that is
    a real question". The writer decides whether it is one, before measuring.
  - The fresh reader could not object. The prompt says "Read only `<path>/USAGE.md`" and
    asks for guesses and doubts about what is on the page. A comparison that is missing is
    neither. The sceptical reader measured, since nobody had told it not to.
- Next time I write the plain Win32 program first, before the example on the library. It
  is the baseline of the benchmark, it shows what the library saves in lines, and it would
  have settled the first page before I wrote it.

## 3. Inefficiency

- **Two quiet windows for one table, and a third set of probes.** The first window
  measured time per packet, where all looked alike. Cycles per packet at a fixed rate was
  the measure that told the candidates apart, and needed another window.
- Between the two, a table of my own was unfair to `iocp`: 32 coroutines waiting to
  receive against one blocking call. A profile showed that waiting receives cost the time,
  and a raw probe showed the same without vtr. One row with one receiving coroutine, in
  the first window, would have shown it at once.
- The window's script looked for `ns/op$`. Output of Windows programs ends in CRLF, so it
  found nothing. A dry run on one benchmark, its summary included, would have shown it
  before the window.
- `uprof.py bench --filter` fails on a filter with a space (H60, filed). I profiled a
  scratch copy with other names.

## 4. Rework

- **`rio_first` was rewritten after the reader's findings.** As it stood, a stranger could
  have news sent to an address that was not theirs, and gone players were never dropped.
  The skill lists "a count or length that a stranger chose", but not an address that a
  stranger chose. For UDP that is the first question.
- The rewrite then refused its 32nd player: `sends = 32` also bounded the tickets. One
  number held two limits. They are separate now.
- `iocp_datagrams` was to show an overflow and did not at first: awaiting each send lets
  the loop receive in between. The sends are spawned now.
- Two builds failed on the `max` macro of `winsock2.h`, one for the benchmark and one for
  the examples. An example that includes a Windows header needs `NOMINMAX`, a line which
  the reader also has to write.
- `default_interface` was documented as wrong under some VPNs before it was fixed
  (`iphelper-defects`). A batch may not change the library, so the order was right, and the
  warning in the guide was the honest state.

## 5. The work product

- `rio`'s page now begins with what it does not do. `ioring`'s compares with a plain
  `ReadFile`, but by a try on a busy machine. That number should be measured in the next
  quiet window.
- The advice "one coroutine receives" is in `iocp`'s guide and README. It is not at
  `receive_from` in the header, where a caller would meet it. It goes in with
  `iphelper-defects`.
- `rio_first` is long for a first program: tickets, timeouts and limits take more room
  than the packets do. A bounded table of peers, proven by a ticket, is what every UDP
  server needs. It would make the example half as long, and belongs in 12m if a second
  program wants it.

## 6. Scripts and tools

- **A mode of the bench runner for a window:** a list of binaries and filters in, one
  table of median and range with the load out, which reads CRLF. I wrote `window.sh` and
  `summary.py` for it in the scratchpad, and changed both between the windows.
- **`usage.py status` could ask for the alternative:** a line in the batch's notes for each
  component, `today: <what the reader uses>, <numbers or "not measured: why">`, and a
  missing one is not `ok`.
- H60 and G60 are filed.

## 7. Instructions

- The skill, section 2: "Run the first program on the obvious alternative" should say
  "on what the reader has today, without any of our libraries".
- The skill, section 5: "Read only `<path>/USAGE.md`" is right for a newcomer, and leaves
  the comparison unread. One more question fits it: "What would you have used without this
  library, and does the page say why not to?"
- The template's "when that is a real question" lets the writer skip it without a word.

## 8. Recommendations

- **skill** (`usage-guide`, section 2): name the alternative as the platform's plain call
  or the standard library; another vtr component comes second. Write that program before
  the example.
- **skill** (section 5): add the question above to the newcomer's prompt.
- **skill** (section 2, the list of other input): add "an address that a stranger chose".
- **template**: the opening paragraph always names what the reader has today, and when that
  is enough.
- **script** (`usage.py status`): the `today:` line, as in section 6.
- **script** (`tools/perf/`): the window runner, as in section 6.
- **skill** (`measure`): before a window, run the whole script once for one benchmark, the
  summary too; and for I/O decide between time and cycles at a fixed rate first.
- **code** (12m): a table of proven UDP peers, once a second program needs it.
