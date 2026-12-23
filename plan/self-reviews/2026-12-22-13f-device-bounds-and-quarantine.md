# Self-review: device-supplied bounds, the PC's tools, and buffers a device may still write

1. **Header.** 2026-12-22. Task C of `plan/briefs/windows-pc.md`, batch 2, steps 1 and 2,
   and the defects found in step 2: the xHCI driver's buffers after a failed halt,
   virtio's structures off their boundary, and then the xHCI driver's reading of a failed
   Stop Endpoint. Phase 13f. Branch `pi`, reviewed at d53aa2293 and the Stop Endpoint
   commit after it; not yet merged into main. Lead's notes: the finds it values most came
   from comparing with an independent source, so for SPI NOR and SDIO that comparison
   comes before the model is written; and, for its own part, it accepted the first table
   of completion codes without asking for its source.

2. **Process.** What I would do in another order:
   - **Compare the completion codes with a working driver before choosing them.** The
     specification could not be read (Intel's site refused; an archived copy is encrypted
     and forbids copying). I chose the codes from memory and wrote "proof" over them. The
     lead asked for the comparison afterwards. It took one reading of Linux's
     `xhci_handle_cmd_stop_ep`, which says that an endpoint shown as Stopped may still
     start.
   - **Look at who owns the storage before the leases.** Keeping the leases of a wedged
     controller was the plan. The rings and contexts are members of the `host` object, and
     two class drivers lend their own members, so static storage became part of the
     contract late, and `xhci_demo.cpp` had to move its objects.
   - **Ask what the fuzzer can see before relying on it.** See section 4, UBSan.

3. **Inefficiency.**
   - `check.py test` was given names that are no ctest names (`kernel_xhci`,
     `xhci_example`). It takes exact names; `check.py list --exact` prints them.
   - `check.py gate` was given `-j`, which it does not have. The jobs come from
     `CMAKE_BUILD_PARALLEL_LEVEL` and `VTR_TIDY_JOBS`.
   - Merging main brought one conflict, in `plan/tools.md`, on a line that both sides had
     fixed for the same docs-check failure.

4. **Rework.**
   - **The Stop Endpoint row, landed wrong.** Context State with Stopped counted as proof.
     On a controller that starts late the endpoint then runs into a buffer that went back:
     the defect the fix was for. Running halted the controller without need. My tests
     passed because the model did what the table said: a model and a driver written from
     one belief cannot find that the belief is wrong. `tests/late_start.hpp` is written
     from Linux's description, and 16 new cases go with it.
   - **Two smaller defects came out of the same handler.** Data that arrived while the
     stop was under way could halt the controller, and a bus error in that time lost the
     data toggle. A Stopped event counted as the transfer's end. No test had put an event
     between the stop and its completion.
   - **The virtio fuzz target proved nothing at first.** It relied on UBSan to report a
     misaligned register access. Its mutant survived. Clang's alignment check skips
     volatile accesses, on purpose. The target now checks each access's boundary itself.
   - **A fuzz crash was the test's model**, which read past its 256 configuration bytes.
     It answers all ones there now, and the input is kept as a seed.
   - **Two mutants survived** (of the quarantine's). One showed a guard in `poll()` that
     nothing needed, which I removed; for the other the test looked at the wrong place,
     and now reads the slot's entry through the model.
   - docs-check failed after a merge of main: a planned script stood in `plan/tools.md` as
     a path in backticks (from 6593dc080). I fixed it here while main fixed it too, which
     made the conflict of section 3.

5. **The work product.**
   - `sim_xhci.hpp` was exactly at its size limit. The DMA domain moved to a header of its
     own to make room; its commands and transfers are the next seam.
   - A wedged controller leaks its leases on destruction. That is right for memory a
     device may write to, and it makes static storage a rule that no check enforces.
   - The README's table now names a source for each row. The specification's rows are from
     memory, and it says so.

6. **Scripts and tools.**
   - **UBSan and volatile, for the Linux lead.** Clang's `-fsanitize=alignment` does not
     check volatile accesses, so linux-asan and linux-fuzz report no misaligned register
     access anywhere. Code that relies on it unknowingly is whatever takes a register's
     offset from the device and reads it through a volatile pointer: `hal/virtio`'s PCI
     transport did, and `vtr::regs`' memory-mapped bus is the shared path for the others.
     I did not look through the tree for more. A checked bus in the tests is the cure: one
     that refuses an access off its boundary.
   - `check.py test NAME` for a name that matches nothing could print the closest exact
     names.

7. **Instructions.**
   - "Models follow public manuals; GPL code behavioural reference only" was right, and I
     read it as a reason to leave Linux closed until asked. A line that says to look at
     another driver's handling of hardware faults, and to cite it as an observation, would
     have caught the Stop Endpoint row.
   - `tests.md` asks for a model that can break each promise. It does not say that the
     model's faults need a source other than the driver's author.

8. **Recommendations.**
   - rule (`tests.md`): where a driver decides that a device is done with memory, each
     answer it accepts names its source: the specification, another driver's recorded
     observation, or an assumption. The model's fault is written from that source.
   - rule (`tests.md`): a fuzz target for register code checks alignment itself, because
     the sanitizer skips volatile accesses.
   - prompt: a lead that reviews such a table asks for the source of each row.
   - code: a checked memory-mapped bus for tests in `vtr::regs`, used by the PCI drivers.
   - script (`check.py test`): the closest exact names when nothing matches.
