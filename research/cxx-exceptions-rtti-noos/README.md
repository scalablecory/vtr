# Probes for cxx-exceptions-rtti-noos.md

The measurements of [../cxx-exceptions-rtti-noos.md](../cxx-exceptions-rtti-noos.md).
Single objects and small static programs only; nothing builds the tree but
`rtti_image.sh`, which builds one image's dependencies in a directory it is given. Output goes to
`build/eh-probe/` of the checkout.

| File | What it is |
|---|---|
| `measure_tu.py` | Recompiles one translation unit with a preset's exact command (from that preset's `compile_commands.json`) four ways: base, `-frtti`, `-fexceptions`, both; prints code, unwind-table, read-only and `type_info` bytes and the runtime symbols the object needs |
| `run_tus.sh` | `measure_tu.py` over `tcp_input.cpp`, `http/src/parser.cpp` and the compositions (`web-app/uefi.cpp`, `web-app/kernel.cpp`, the two `constrained_demo.cpp`) on the five no-OS presets |
| `probe.cpp` | One program, built `-DPROBE_RC` (error as a value), `-DPROBE_EH` (thrown through a destructor and caught), `-DPROBE_RTTI` (one `dynamic_cast`); `-DPROBE_MIX` moves the middle frame to `probe_mix.cpp` |
| `probe_mix.cpp` | The middle frame built `-fno-exceptions`, as a vtr library is |
| `stubs.c` | The smallest C library the toolchains' runtimes link against; its contents are a result |
| `sys.S` | `_start` and `exit` per architecture, so the programs run as static Linux processes (natively or under qemu-user) without libc; sets the thread pointer the runtimes use |
| `eh_end.S` | The zero word ending `.eh_frame`, which a `-nostartfiles` RV32 link lacks |
| `run_link.py` | Builds and links `probe.cpp` per target and mode against the stock runtime with `--gc-sections`, prints section sizes, the C-library symbols wanted and the exit status |
| `heap.sh` | Reads, under gdb, the bytes the runtime `malloc`ed at start-up and after one throw |
| `sizes.py` | Allocated section bytes (code, read-only data, unwind tables) of every image in the five no-OS build trees, as JSON |
| `compare.py` | Two `sizes.py` results as the tables of `unwind-table-sizes.md` |
| `unwind-table-sizes.md` | Every image's size before and after phase 13j's E2 kept the unwind tables |
| `rtti_image.sh` | Builds one image of a preset with RTTI on (through `rtti_cc.sh` and `rtti_link.sh`, launchers that turn `-fno-rtti` into `-frtti` and link the in-tree runtime) and without |
| `rtti_sizes.py` | The type-info objects, names and class vtables, and the allocated bytes, of images |
| `type-info-sizes.md` | The M1 images' type-info bytes with RTTI on (phase 13j's E4b) |
| `map_sizes.py` | A GNU ld link map's bytes per object of the archives named, by section |
| `ehabi-runtime-size.md` | The EHABI exception runtime's bytes in a Cortex-M image (phase 13j's E5) |
| `e6-image-sizes.md` | Every M1 image's and the link probes' size before and after phase 13j's E6 turned exceptions and RTTI on, and where the growth is |
| `e7_sizes.py` | Section groups and the unwinder's and runtime's bytes of images, and a comparison of two or three results as Markdown rows |
| `e7-image-sizes.md` | The M1 images' size before and after phase 13j's E7 made the executor loop `noexcept` and exceptions cross `co_await` |

Commands, from the checkout root, with the presets configured in the main checkout's
`build/` (any configured `build/` works: `B=... run_tus.sh`):

```sh
sh research/cxx-exceptions-rtti-noos/run_tus.sh          # about 15 minutes at load 20
python3 research/cxx-exceptions-rtti-noos/run_link.py    # a minute
sh research/cxx-exceptions-rtti-noos/heap.sh             # after run_link.py
```

Exit codes of the linked programs: 0 right answer and one cleanup; 1 wrong answer or a
skipped destructor; 97 `std::terminate` (the terminate handler in `stubs.c`); 99
`abort`; 96 to 98 other runtime stubs; negative, a signal.
