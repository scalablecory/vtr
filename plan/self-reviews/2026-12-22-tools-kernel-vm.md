# Self-review: tools/kernel_vm.py

1. **Header.** 2026-12-22. Task: `plan/tools.md`, "From the 12g host HTTPS handshake
   self-review", the `tools/kernel_vm.py` item. Branch `worktree-agent-ad15777f0e9dacd87`,
   merged as 25933e90d. Lead's notes: decided three open points after my first report
   (keep the calling user as the default; no `zstd` program, so load modules compressed
   through `CONFIG_MODULE_DECOMPRESS`; prune old init builds from the cache). The second
   round was clean; deps passed after the merge.

2. **Process.** The order worked: read the scratch scripts, write `init.c` and the tool,
   smoke-boot (`sh -c 'id; uname -r; exit 3'`, 1.2 s) before writing a single test, then
   the unit tests and the spec. Booting first was the right call: it showed at once that
   kernel lines were already filtered, the status port worked, and setpriv kept the groups.
   What I would change: I should have checked `/boot/config-<release>` for
   `CONFIG_MODULE_DECOMPRESS` before choosing to decompress. The brief said "decompressed",
   Python 3.12 has no zstd, and I reached for the `zstd` program and flagged it as a
   decision instead of checking the kernel first. That cost the second round. I had in
   fact grepped the config (to check 9P_FS and friends) and seen `MODULE_DECOMPRESS=y`, but
   did not act on it.

3. **Inefficiency.** Very little build time: one target (`uring_descriptor_test` on
   linux-clang, 17 steps, 0.2 s after a 2.8 s configure). The real cost was rounds:
   - `ci.sh deps` ran three times (7 s fail, 106 s, 107 s). The first failed only on
     decision 0049's Governs line (`0049: cited in tools/kernel_vm.py, not in its Governs
     line`). `tools/decisions.py check` alone takes under a second and would have found it
     before the commit.
   - `init.c` was not formatted by `check.py lint` (it reports "no changed C++ sources" for
     a `.c` file), so I ran `clang-format-20 --dry-run` by hand, piped the result into the
     scratchpad, read it, and rewrote the file with Write. That cost a second real run,
     because the init hash changed.

4. **Rework.**
   - The 0049 Governs line. Cause: I wrote "decision 0049" in a docstring to explain the
     pinned QEMU. The worker file's rule ("The first time you cite a decision record in a
     new place, extend its Governs line") applies to tools too; I read it as being about
     design documents.
   - zstd replaced by in-kernel decompression (above). Cause: I followed the brief's
     wording over what the kernel offers; neither the brief nor the scratch scripts said
     the kernel can load `.ko.zst` itself.
   - `pwd.struct_passwd(...)` built in a test printed "Exception ignored in tp_clear"
     at exit; I replaced it with a `SimpleNamespace`. Small.
   - After a `from` changed (`'mods/%02d-%s.ko'` to `'mods/%02d-%s'`), `--check-spec`
     flagged the entry as STALE at once, as it should.

5. **The work product.** The shape is right for its size: one Python file of pure helpers
   plus `boot()`/`main()`, and a 200-line `init.c`. Two gaps I would close only if the
   tool grows:
   - `main()` has no test, so the line that passes `kernel_decompresses` through to
     `module_payload` is unproven offline (the real run covers it). Splitting out a
     `prepare(args) -> (qemu_cmd, image_bytes)` would make it testable.
   - The `init.c` paths (the compressed-module flag, the chdir failure, exec failure ->
     127) are checked only by the real runs, not by any mutation entry. A QEMU-backed
     unittest gated on `/dev/kvm` and a 6.14 kernel would cost about 1 s each; it could
     go in a separate test file kept out of `ci.sh deps` discovery.
   Not worth doing now.

6. **Scripts and tools.**
   - `check.py lint FILE.c` should clang-format a C file under `tools/` (or say it is
     skipped). Today it prints "no changed C++ sources" and passes, which reads as success.
   - A `decisions.py check --changed` (or have `check.py lint` run `decisions.py check`)
     would have caught the Governs refusal in under a second instead of in deps.
   - I timed runs with `S=$(date +%s.%N) ... bc` three times; `tools/run.py` or a
     `--time` flag on the tool would do it, but this is minor.

7. **Instructions.**
   - The brief: "the 9p, 9pnet, 9pnet_virtio, netfs and overlay modules copied ...,
     decompressed". "Decompressed" was a means, not a requirement; worded as the goal
     ("loadable by init") it would have pointed at `MODULE_INIT_COMPRESSED_FILE`. The
     brief also said "uid 1000 (the default)" where the intent was the calling user.
   - `vtr-worker.md`: "The first time you cite a decision record in a new place, extend
     its Governs line in the same commit." It is under "Plan and records", which a
     tools-only item reads as not applying. A line in `.claude/rules/tools.md` would catch
     it: a decision number in a tool's docstring or comment needs the Governs entry too.
   - `.claude/rules/tools.md`: "a new external program needs a decision record". It does
     not say whether a stock system utility (`zstd`, `cpio`, `setpriv`) counts. I asked;
     a line saying so would save the question.

8. **Recommendations.**
   - rule (`tools.md`): citing a decision number in a tool's text extends that record's
     Governs line; run `tools/decisions.py check` before committing.
   - rule (`tools.md`): say whether a distribution's stock utility counts as a "new
     external program".
   - script (`check.py lint`): format or explicitly report `.c` files under `tools/`.
   - prompt (tool briefs): state what the result must do, not the means ("modules the
     guest can load", "the calling user"), when the means came from a scratch script.
   - code (optional): a KVM-gated smoke test of `kernel_vm.py` (exit 0, exit 1, signal,
     127) outside `ci.sh deps`, if the tool gets more users.
