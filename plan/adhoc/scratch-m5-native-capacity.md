# Selected native capacity progress

Base: 2143f9b9b33f979c2d0ff4bba54ac02cc6237efc.

Inventory: source publication runs recover_source; native recycling runs one waiter.
Neither observes a completed operation slot released later by finish_slot. SQEs
return when the kernel consumes submissions, separately from CQE observation.

| Waiting state | Required resource | Planned observation |
| --- | --- | --- |
| Active buffer-starved read | Published buffer, slot, SQE | Selected loop pass |
| Canceled/closed buffer-starved read | Slot, SQE for queued NOP | Selected loop pass |
| Permanently empty source | Source publication | Existing owned observer |
| Initial read admission failure | Existing no_buffer_space result | Outside this unit |

Implement a selected event source around the existing native ring, with bounded
waiter inspection and no source acquisition on native capacity inspection. Keep
ordinary ring state and calls unchanged. Prove actual executor composition, both
capacity resources, terminal operations, orderings, multiple waiters and idle costs.
Build both compilers first, measure ordinary consumers and selected layout, then
run lifetime coverage, focused mutations and component gates. Report remaining
production root migration separately. No source edits while jobs run.
