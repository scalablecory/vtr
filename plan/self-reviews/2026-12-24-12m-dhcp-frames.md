# Self-review: dhcp-frames, the DHCP clients' defects and their frames

## 1. Header

- 2026-12-24; phase 12h's items "From phase 12l, dhcp6's guide"; branch `dhcp-frames`,
  merged as 74c6164c5.
- The lead: no conflicts and no fixes. After the merge `deps`, four host tests on three
  presets, `m1_uefi` on both architectures, `hello_web_qemu_dns6` and `dhcp_test` on
  windows-clang passed.

## 2. Process

- The largest number, a `run` frame of 30,648 bytes, was found by a guide's reader and not
  by us. Everything needed to see it was in the tree: `tools/frames/frames.py list` on
  `dhcp6_test` prints it first. Nobody ran it, since nothing asks for it: `frames.json`
  budgets exist only where somebody already suspected a frame.
- What would have shown it: a list over every binary with a limit. I measured one after the
  merge: `frames.py list` on the 302 linux-clang binaries over 100 KB takes 52 s wall with
  three jobs (120 s of processor time), on binaries that are already built. It gives 1,293
  distinct names. Without tests and models, 107 library coroutines are at 4 KB or more, 65
  at 8 KB, 27 at 16 KB and 19 at 32 KB. The largest are `exfat::repair` (66,544),
  `http2::detail::serve_counted` (60,192), `msc::disk::start` (49,048),
  `http::serve_connection` (45,360) and `cdc::supervisor::run` over the LAN95xx (45,224).
- It is worth a check, at 16 KB and with the 27 names of today as exceptions that may only
  fall. 8 KB would begin with 65 exceptions, which nobody would read. One minute is too much
  for `ci.sh deps`; it fits the outer tier after its builds, or the lead's checks after a
  batch. Clang only: GCC elides nothing, so its frames are small and its cost is the number
  of allocations, which this check does not see. That is its limit: it finds the frames, and
  says nothing about how many live at once.

## 3. Inefficiency

- The `hello_web` footprint and the page heap were measured before the scope object replaced
  `catch (...)`, and had to be measured again. Measure an image after the last change of
  shape, and once early only to reject a design.
- `dhcp6_test.cpp` met the 1,500 line limit at the end; the codec cases then moved to a file
  of their own. The worker brief says to look first. I did not.

## 4. Rework

- Two mutants survived twice, for one cause: I wrote the check before I listed what the
  mutant leaves wrong. In `dhcp` the reset of the lease healed the stale state, and only
  `expirations == 0` shows it; in `dhcp6` only the state after `run()` does.
- One survivor was hidden: a chain of commands with `;` ended with a command that
  succeeded. Each mutation run is now a command of its own.
- The cleanup was first `catch (...)` with `throw;`. That linked `_Unwind_Resume_or_Rethrow`
  into images that had not linked it. A scope object does the same at no such cost.
- Tests of `start_over` looked at the client in the step that had told it, before its
  deferred work ran; and fixtures destroyed a client whose `run()` had not ended.
- `compliance.py check` reported four tests as missing because their new file was not yet
  tracked by git. The message does not say so.

## 5. The work product

- Each client has the fix in its own code: a state's step is a task in a variable, so that
  Clang does not put it in the caller, and one call site serves each large callee. The next
  client will make the same mistake. A helper would need a name for "await this, but not in
  my frame"; I left it out because `co_await std::move(step)` is one line, and a check of
  the sizes catches more than a helper that must be remembered.
- The single-instance block from decision 0040 was in both clients all along and unused on
  Clang: elision went around it. Nothing measured that the block was used. The frame tests
  now fail if the frames move back.

## 6. Scripts and tools

- I read the list of one binary at a time. `frames.py list` could take several binaries and
  a lower limit, and print the largest size of each name once: this replaces the shell loop
  and the `awk` I needed for the numbers above.
- `frames.py` shows what one coroutine holds. The peak over a program's life came from a
  counting allocator in `dhcp_cost.cpp`, written for this. Coroutines that take no allocator
  (USB, SD) cannot use it.

## 7. Instructions

- `.claude/agents/vtr-worker.md` says "Before writing a check meant to kill mutants, list the
  mutants it must kill". It is right, and I followed it only after two failures.
- `.claude/rules/code.md` says "A coroutine awaits each callee coroutine from one call site"
  and tells you to list the largest Clang frame at the first build. Both clients broke it,
  some of it written before the rule. It leaves out the larger part here: *different* callees
  that never run together add up as well, and a task in a variable is the way out. In USB,
  done next, the variable alone was not enough: when Clang inlines the call that makes the
  task, a second pass puts its frame in the caller all the same. `[[gnu::noinline]]` on the
  callee prevents that.

## 8. Recommendations

- script: `frames.py list` with several binaries, a lower limit and one line for each name;
  then a check at 16 KB with exceptions that may only fall, outside `ci.sh deps`.
- rule: add to `code.md`'s call-site bullet, "Callees that never run together add up too:
  where one more allocation is acceptable, make the callee `[[gnu::noinline]]`, make its
  task in a variable and `co_await std::move(step)`. The step can then be refused a frame on
  Clang too: test what that leaves."
- script: `compliance.py check` names a missing test's file when it exists and is untracked.
