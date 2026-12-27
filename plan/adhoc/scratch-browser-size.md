# Scratch: what a search of the network costs an image

Removed before the report. Plan item: 12m, section G, "A browser costs an image 75,168
bytes". The whole brief is in `build/brief.md` of the worktree.

1. An image of `examples/fridge` that looks for something in the network, with a footprint
   gate; `freestanding_link_probe` calls `next()` and has one table.
2. Where the bytes go: by function, before any change.
3. Reduce, largest first, a commit a step with its number; the random model
   (`neighbors_model.hpp`) decides that nothing else changed.
4. `qemu-aarch64`, frames, memory; mutations, fuzzing, one gate.
