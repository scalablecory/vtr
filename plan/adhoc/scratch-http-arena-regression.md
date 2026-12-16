# Scratch: the http parse regression since d5389ca0 (work in progress, removed before the report)

Phase 13k, "The regression stands today". In order:

- [ ] Build `http_bench` (linux-clang) today, and at d5389ca0's parent with today's
      harness (`--iterations`); `insn.py --by-function` on the two parse cases and the
      browser round trip, both builds.
- [ ] Name the functions that grew; write the finding into the plan item.
- [ ] Recover it in how the arena is used on the hot path (no revert; arenas stay, blocks
      on demand, allocations above a block's size fall back to the heap).
- [ ] footprint diff on hello_web (kvm-x86_64) at the first build.
- [ ] Mutation entries on what changes; `check.py gate http` (`--only release` first);
      http2's tests if touched.
- [ ] Before and after in the README's Benchmarks; tick the item.
- [ ] Merge main; `readme_image.py measure --build --check`, `hello_web_qemu`,
      `ci.sh deps`.
