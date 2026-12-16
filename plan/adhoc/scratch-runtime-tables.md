# Scratch: 0113 item 15, the stack's tables sized at run time (work in progress, removed before the report)

Phase 12g, "Pools draw pages on demand", (i); design only. In order:

- [ ] Read `stack_limits`, `sized_stack<Limits>` and the tables in libraries/net/netstack;
      list each per-entry table with its entry size; hello_web's total (105,664 bytes)
      from `nm -S` on its image if one is built, else from sizeof.
- [ ] Decide which tables become run-time sized, sized once or grown, and why.
- [ ] The default limit from discovered RAM: formula, how each platform reports RAM,
      worked examples (Pi 3B, QEMU hello_web's -m).
- [ ] API change, footprint and performance estimate, gates.
- [ ] Write 0113 item 15; open questions; sub-items (i1, ...) in the phase file.
- [ ] `decisions.py check`, `docs_check`, `plan.py write`, `plan.py check`, `ci.sh deps`.
