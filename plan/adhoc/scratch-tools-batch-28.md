# Scratch: tools batch 28

Items in `plan/tools.md`, in this order, a commit each: N176, N170 (presets side by side),
N177, N174, N175, N172, N173. Removed before the report.

- N176: a list of tests that `users` names today is priced from recorded times; those that
  fit the bound together run, on their preset; the rest is printed shortest first with
  price and command. A test without a recorded time is not cheap.
- N170: one lock over the presets: shared by builds and ordinary tests, alone for a test
  with a `RESOURCE_LOCK` or the label `quiet`.
- N177: ratios from recorded times of linux-gcc and the standalone build.
- N174: decide between checking the keys and removing them.
- N172: measure, then keep what CMake said under a key of all that it read.
