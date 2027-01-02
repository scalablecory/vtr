# Self-review: the receive contract, part A (0297 step 3)

2027-01-02, `plan/adhoc/phase-16-receiving.md`, branch `worktree-agent-a142e0c4361d45b54`;
part A at 0320c9f28, its reader's eight findings at e0fc176b8 and f17a42a8c.

- **Process.** The table of holders had a row for each thing the peer does and none for
  what the stack does by itself, so a use after free went through four callers of
  `abort()`. A table of ends lists the callers of the function that frees, by grep, not by
  memory.
- **Process.** `most_unread()` is a promise about the future, and I tested it as a value.
  A promise gets a search that holds the peer to it; that is red in seconds.
- **Rework.** Two of my first tests measured themselves: one clock without timers, windows
  compared while one side's answer was still delayed. The window never grew in four of my
  set-ups (half a window for each round trip is a fixed point); a trace of `window_` in
  gdb said so in one run, after three guesses. Print the state before changing the test.
- **Rework.** Two repairs of one fault hid each other from the mutants. Each needed a case
  in which the other can't act; looking for it showed the true reason of the second, and a
  defect of its own: a full card asks only the first connection in its queue.
- **Rework.** Twelve mutation entries stayed "prepared" over a report. Six did not do what
  I had said of them (a hang, one that did not build, four lived). Three of the four
  showed two rules that no case had: a part of the bytes ends no wait, and consuming tells
  the sender at once.
- **Rework.** The fuzz target counted with the old size of a buffer's head. It wasn't run
  after the commit that changed the head; the minute belongs beside that commit.
- **Recommendations.** rule (tests): a bound that repeats a struct's size in a test or
  fuzz target names the struct, or takes the size from it. agent: a mutation entry that
  has not run is not mentioned in a report as evidence. code: the order of
  `retry_blocked_output`.
