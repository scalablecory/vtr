# Self-review: an unfinished streamed response with an invalid status gets its 500

- Date: 2026-12-21. Task: phase 11b sub-item "A streaming handler that sets a status
  outside 200 to 599 and returns without `finish()` gets no response".
- Branch `worktree-agent-a691da3282a0ff690`, tip 676676e6; merged to main as 67fe8f79
  (deps rc=0). The lead's notes reported no conflicts and no fixes.

## Process

- Reading `response_stream` before writing code paid off. It showed that the proposed
  check (`!out.started()`) misses a buffered, unflushed write and would put a 500 after
  `abort()`. The right guard is `!head_sent_ && !finished_`.
- The test went in before the fix and failed as expected. I would do the same again.
- The proposal put the case in `http_test.cpp`. Its `stream_handler::stream` is at its
  size-ratchet limit (164 of 164), so the cases went into `http_mixed_test.cpp` instead.
  `size_check.py` only prints `[ok]`; I found the limit by calling `measure()` from
  Python. Knowing it before writing the case would have saved a detour.
- The first footprint run came before the edge-case tests, which was the right order. It
  showed +232 bytes and led to a cheaper design (+102).

## Inefficiency

- Each footprint try took about 40 s. Three runs found the cost of each part (the
  check +94, releasing the lease +138, the `&in` fallback +8). That bought a real
  saving.
- The first background job chained the footprint diff with `readme_image.py measure
  --check`. The check exits 1 on drift that the change itself causes, so its result told
  me nothing until I compared the numbers with the base by hand.
- `mutate --since main` on the http spec selects 181 entries (2.7 h), because the change
  touches `server_head.hpp` and the `http_mixed_test` oracle. `--test http_mixed_test`
  (12 entries, about 1.5 min) was the usable selection.

## Rework

- The buffer release (`out.pending_ = {}`) was replaced by passing `&in` to `send_error`
  after the footprint diff. The cause was designing before measuring. The rule says to
  measure at the first build, and I did; the first build simply carried the costlier
  design.
- The README and CHANGELOG wording was edited three times as the cases grew from 2 to 5.

## The work product

- The fix is two lines and one argument, in the right place.
- The body-status precedence change is a side effect I chose for simplicity, not
  something the brief asked for. It is recorded as an open sub-item.
- The plain streaming kind has no case of its own. Splitting `http_test.cpp`'s
  `stream_handler` (at its limit) would let future streaming cases go there. That split
  is worth doing the next time someone touches that file.

## Scripts and tools

- Wanted: `size_check.py --report FILE` printing each file and function with its size
  and its limit or exception. This time it meant ad-hoc Python against `measure()`.
- Wanted: a mode for `readme_image.py measure --check --base REV` that separates drift
  already on main from drift the branch causes.
- `check.py list --exact http` truncates at 40 with "156 more" from other components.
  The `--limit` flag works, but the default hides that the http list is complete.

## Instructions

- The brief named a file for the test ("one case in http_test.cpp") without checking
  its size ratchet. Briefs that name a test file could note its headroom.
- "readme_image.py measure --build --check at the same time" did not say what to do
  when the change itself causes the drift. I rewrote the numbers, as the previous worker
  did.

## Recommendations

- script: `size_check.py --report` (sizes against limits for given files).
- prompt: a brief that names a test file checks its size ratchet first.
- script: a `readme_image.py --check` that reports the branch's own drift apart from
  drift already on main.
- rule: before adding a fallback buffer or a lease release on an error path, measure
  both options with `footprint.py diff`. An inline lease destructor in a coroutine
  resume function costs about 140 bytes.
