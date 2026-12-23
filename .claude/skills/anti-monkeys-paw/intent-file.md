# Writing INTENT.md

One file at the project's root, under about 150 lines, that a newcomer could read to know
what this user would want. Create it from the record (requests, corrections, decision
records, the README, the history), then ask the user to correct it once.

It is about the project, and only what the user wants it to be. Left out: what agents got
wrong and how it was found (the review or plan that found it), how the user likes sessions
run (the working rules or memory), and anything true of one task only.

Sections:

1. **What this is for.** The purpose, who it is for, and what would disappoint them.
2. **In their words.** Directions that outlive one task, as quotes: `"..." (date, source)`.
   One line under each, at most, saying what it was about.
3. **When goals conflict.** Which one won, each time the user chose, with the quote.
4. **Turned down.** What the user refused or had undone, and the reason they gave.
5. **Guesses to confirm.** The few things an agent believes they want without a quote (the
   reviewer calls these readings). Once the user confirms one, it moves up with its date;
   once they strike one, it goes.

Rules for the file:

- A quote is exact: search its source for it before you commit. Shorten with "..." only
  where the meaning stays; never merge two.
- Nothing goes beside a quote that the user did not say. A consequence you draw from it is
  a guess, in section 5, however obvious.
- A newer direction replaces the older one in place; the history is in version control.
- Never rewrite the file from itself. Go back to the sources, because each summary of a
  summary drifts.
- Task details, status and rules already written elsewhere stay out; link to them.
